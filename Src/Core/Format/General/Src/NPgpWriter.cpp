#include "NPgpWriter.h"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDeflateEncoder.h"
#include "NParallelEncoder.h"
#include "NPgpCipher.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 NEW_HEAD = 0xC0;
constexpr quint8 LONG_LENGTH = 0xFF;
constexpr quint8 FIRST_PART = 224; // parts with a size that is a power of two

quint8 MakeHead(const NPgpKind kind)
{
    return static_cast<quint8>(NEW_HEAD | static_cast<quint8>(kind));
}

// The packet with the file: its name, its time, and the data
class NLiteralSource final : public NByteSource
{
public:
    NLiteralSource(const NPackItem& item, const NPackInput& input)
        : data(input.Open(item))
    {
        constexpr qsizetype MAX_NAME = 255;
        QByteArray name = item.path.section(QLatin1Char('/'), -1).toUtf8();
        name = name.size() > MAX_NAME ? QByteArray() : name;
        const qint64 modified = NTimeEncoder::ToUnix(item.modified);
        const bool isInRange = modified > 0 && modified <= std::numeric_limits<quint32>::max();
        NByteBuilder head;
        head.AddU8('b');
        head.AddU8(static_cast<quint8>(name.size()));
        head.AddBytes(name);
        head.AddBe(isInRange ? static_cast<quint32>(modified) : 0);
        const QByteArray bytes = ToBytes(head);
        this->left = NPackInput::GetSize(item) + static_cast<quint64>(bytes.size());
        this->pending = QByteArray(1, static_cast<char>(MakeHead(NPgpKind::LITERAL)));
        StartPart();
        this->pending += bytes;
        this->partLeft -= static_cast<quint64>(bytes.size());
    }

    [[nodiscard]] size_t Read(quint8* out, const size_t size) override
    {
        if(this->pending.isEmpty() && this->partLeft == 0 && this->left > 0)
        {
            StartPart();
        }
        if(!this->pending.isEmpty())
        {
            const size_t count = std::min(size, static_cast<size_t>(this->pending.size()));
            std::memcpy(out, this->pending.constData(), count);
            this->pending.remove(0, static_cast<qsizetype>(count));
            return count;
        }
        const size_t count = this->data->Read(out, static_cast<size_t>(std::min<quint64>(size, this->partLeft)));
        this->partLeft -= count;
        return count;
    }

    [[nodiscard]] static QByteArray ToBytes(const NByteBuilder& builder)
    {
        const std::vector<quint8>& bytes = builder.GetBytes();
        return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    }

private:
    // Large files need several parts, because a length has only 32 bits.
    void StartPart()
    {
        constexpr quint8 PART_BITS = 30;
        constexpr quint64 PART_SIZE = 1ULL << PART_BITS;
        NByteBuilder length;
        if(this->left > std::numeric_limits<quint32>::max() - PART_SIZE)
        {
            this->partLeft = PART_SIZE;
            length.AddU8(FIRST_PART + PART_BITS);
        }
        else
        {
            this->partLeft = this->left;
            length.AddU8(LONG_LENGTH);
            length.AddBe(static_cast<quint32>(this->left));
        }
        this->left -= this->partLeft;
        this->pending += ToBytes(length);
    }

    NSourcePtr data;
    QByteArray pending;
    quint64 left = 0;     // behind this part
    quint64 partLeft = 0; // without the pending bytes
};

// Encrypts the data and writes it in parts, because its size is not known before.
class NSealingSink final : public NByteSink
{
public:
    NSealingSink(NByteSink& sink, const QByteArray& key)
        : sink(sink)
        , aes(key)
        , hash(QCryptographicHash::Sha1)
    {
        constexpr quint8 VERSION = 1;
        NByteBuilder start;
        start.AddU8(MakeHead(NPgpKind::SIGNED_ENCRYPTED));
        sink.Write(start.GetBytes());
        this->buffer.push_back(VERSION);
        // A random block, and its last two bytes again
        QByteArray head(static_cast<qsizetype>(NBlockCipher::BLOCK_SIZE), '\0');
        std::ranges::generate(head, []
                              {
                                  return static_cast<char>(QRandomGenerator::system()->generate());
                              });
        Write(head + head.last(2));
    }

    using NByteSink::Write;
    void Write(const quint8* data, const size_t size) override
    {
        constexpr quint8 PART_BITS = 20;
        constexpr size_t PART_SIZE = size_t{ 1 } << PART_BITS;
        this->hash.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
        for(size_t index = 0; index < size; index++)
        {
            if(this->maskPos == this->mask.size())
            {
                this->aes.Encrypt(std::span(&this->mask, 1)); // It holds the last encrypted block.
                this->maskPos = 0;
            }
            this->mask[this->maskPos] ^= data[index];
            this->buffer.push_back(this->mask[this->maskPos]);
            this->maskPos++;
            if(this->buffer.size() == PART_SIZE)
            {
                this->sink.Write(QByteArray(1, static_cast<char>(FIRST_PART + PART_BITS)));
                this->sink.Write(this->buffer);
                this->buffer.clear();
            }
        }
    }

    void Finish()
    {
        constexpr char HASH_HEAD = '\xD3';
        constexpr char HASH_SIZE = 20;
        Write(QByteArray(1, HASH_HEAD) + HASH_SIZE);
        Write(this->hash.result());
        NByteBuilder length;
        length.AddU8(LONG_LENGTH);
        length.AddBe(static_cast<quint32>(this->buffer.size()));
        this->sink.Write(length.GetBytes());
        this->sink.Write(this->buffer);
    }

private:
    NByteSink& sink;
    NAes aes;
    QCryptographicHash hash;
    std::vector<quint8> buffer;
    NBlockCipher::NBlock mask{};
    size_t maskPos = NBlockCipher::BLOCK_SIZE;
};

}

QStringList NPgpWriter::GetSuffixes() const
{
    return { QStringLiteral("gpg") };
}

bool NPgpWriter::CanPackMany() const
{
    return false;
}

bool NPgpWriter::CanEncrypt() const
{
    return true;
}

void NPgpWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint8 VERSION = 4;
    constexpr quint8 REPEATED = 3;
    constexpr quint8 ROUNDS = 0xFF;      // 65 MB
    constexpr quint8 PACKED_HEAD = 0xA3; // in the old form, which can end with the data
    constexpr quint8 DEFLATE = 1;
    constexpr qsizetype KEY_SIZE = 32;
    constexpr quint8 BODY_SIZE = 13;
    const QList<NPackItem> files = job.GetFiles();
    if(job.password.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::ENCRYPTED);
    }
    if(files.size() != 1)
    {
        throw NArchiveError(NArchiveErrorKind::NEEDS_CONTAINER);
    }
    std::array<char, sizeof(quint64)> salt;
    qToLittleEndian(QRandomGenerator::system()->generate64(), salt.data());
    const QByteArray saltBytes(salt.data(), salt.size());
    NByteBuilder session;
    session.AddU8(MakeHead(NPgpKind::PASSWORD_SESSION));
    session.AddU8(BODY_SIZE);
    session.AddU8(VERSION);
    session.AddU8(NPgpCipher::AES256);
    session.AddU8(REPEATED);
    session.AddU8(NPgpCipher::SHA256);
    session.AddBytes(saltBytes);
    session.AddU8(ROUNDS);
    out.Write(session.GetBytes());
    const QByteArray key = NPgpCipher::HashPassword(QCryptographicHash::Sha256, job.password.toUtf8(), saltBytes, NPgpCipher::GetHashedSize(ROUNDS), KEY_SIZE);
    NSealingSink sink(out, key);
    sink.Write(QByteArray(1, static_cast<char>(PACKED_HEAD)) + static_cast<char>(DEFLATE));
    NDeflateEncoder encoder(job.level);
    encoder.SetMonitor(input.GetMonitor());
    NLiteralSource source(files.first(), input);
    NParallelEncoder::Run(source, encoder, sink);
    sink.Finish();
}

}
