#include "NAesCryptFormat.h"

#include <QFileInfo>
#include <QMessageAuthenticationCode>

#include "NByteParser.h"
#include "NChainSource.h"
#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NKeyMaker.h"
#include "NMemorySource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 LAST_VERSION = 3;
constexpr quint8 EXTENDED_VERSION = 2; // from here on, notes can follow the version

// Checks the signature of the encrypted data at its end.
class NSignedSource final : public NByteSource
{
public:
    NSignedSource(NSourcePtr source, quint64 size, const QByteArray& key, QByteArray expected)
        : source(std::move(source))
        , left(size)
        , mac(QCryptographicHash::Sha256, key)
        , expected(std::move(expected))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, static_cast<size_t>(std::min<quint64>(size, this->left)));
        this->mac.addData(QByteArrayView(out, static_cast<qsizetype>(count)));
        this->left -= count;
        if(this->left == 0 && count > 0 && this->mac.result() != this->expected && !IS_FUZZING)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        return count;
    }

private:
    NSourcePtr source;
    quint64 left;
    QMessageAuthenticationCode mac;
    QByteArray expected;
};

QByteArray Decrypt(const QByteArray& data, const QByteArray& key, const QByteArray& startBlock)
{
    QByteArray plain(data.size(), '\0');
    NChainSource(std::make_unique<NMemorySource>(data), key, startBlock).ReadExact(reinterpret_cast<quint8*>(plain.data()), static_cast<size_t>(plain.size()));
    return plain;
}

}

QStringList NAesCryptFormat::GetSuffixes() const
{
    return { QStringLiteral("aes") };
}

bool NAesCryptFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 5;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.size() == static_cast<qsizetype>(HEAD_SIZE) && head.startsWith(MAGIC) && head[3] >= 1 && head[3] <= static_cast<char>(LAST_VERSION) && head[4] == '\0';
    return isMatch;
}

QByteArray NAesCryptFormat::MakeKey(const QString& password, const QByteArray& startBlock)
{
    constexpr int ROUNDS = 8192;
    QByteArray letters;
    for(const QChar letter : password)
    {
        letters += static_cast<char>(letter.unicode());
        letters += static_cast<char>(letter.unicode() >> 8);
    }
    QByteArray key = startBlock;
    key.resize(static_cast<qsizetype>(KEY_SIZE), '\0');
    for(int round = 0; round < ROUNDS; round++)
    {
        key = QCryptographicHash::hash(key + letters, QCryptographicHash::Sha256);
    }
    return key;
}

NArchiveReaderPtr NAesCryptFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 HEAD_SIZE = 5;
    constexpr quint32 MAX_ROUNDS = 10'000'000;
    constexpr quint64 SIZE_FIELD = 1;
    const QString password = file->GetPassword();
    const quint8 version = static_cast<quint8>(file->ReadBlock(0, HEAD_SIZE)[3]);
    quint64 pos = HEAD_SIZE;
    if(version >= EXTENDED_VERSION)
    {
        quint16 size = 0;
        do
        {
            size = NByteParser(file->ReadBlock(pos, sizeof(quint16))).ReadBe16();
            pos += sizeof(quint16) + size;
        } while(size > 0);
    }
    const bool isNewest = version == LAST_VERSION;
    quint32 rounds = 0;
    if(isNewest)
    {
        rounds = NByteParser(file->ReadBlock(pos, sizeof(quint32))).ReadBe32();
        pos += sizeof(quint32);
        if(rounds == 0 || rounds > MAX_ROUNDS)
        {
            ThrowDamaged();
        }
    }
    const QByteArray start = file->ReadBlock(pos, BLOCK_SIZE);
    pos += BLOCK_SIZE;
    const QByteArray key = isNewest ? NKeyMaker::MakePbkdf2(QCryptographicHash::Sha512, password.toUtf8(), start, IS_FUZZING ? 1 : static_cast<int>(rounds), static_cast<qsizetype>(KEY_SIZE)) : MakeKey(password, start);
    const QByteArray sealed = file->ReadBlock(pos, BLOCK_SIZE + KEY_SIZE);
    pos += BLOCK_SIZE + KEY_SIZE;
    const QByteArray signedData = isNewest ? sealed + static_cast<char>(version) : sealed;
    if(QMessageAuthenticationCode::hash(signedData, key, QCryptographicHash::Sha256) != file->ReadBlock(pos, HASH_SIZE) && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    pos += HASH_SIZE;
    const QByteArray inner = Decrypt(sealed, key, start);
    const QByteArray dataStart = inner.left(static_cast<qsizetype>(BLOCK_SIZE));
    const QByteArray dataKey = inner.mid(static_cast<qsizetype>(BLOCK_SIZE));

    const quint64 tailSize = HASH_SIZE + (isNewest ? 0 : SIZE_FIELD);
    if(file->GetSize() < pos + tailSize || (file->GetSize() - pos - tailSize) % BLOCK_SIZE != 0)
    {
        ThrowDamaged();
    }
    const quint64 dataSize = file->GetSize() - pos - tailSize;
    const QByteArray tail = file->ReadBlock(pos + dataSize, tailSize);
    quint64 size = dataSize;
    if(isNewest && dataSize > 0)
    {
        // The last block tells how many bytes of it were added.
        const QByteArray before = dataSize > BLOCK_SIZE ? file->ReadBlock(pos + dataSize - 2 * BLOCK_SIZE, BLOCK_SIZE) : dataStart;
        const quint8 added = static_cast<quint8>(Decrypt(file->ReadBlock(pos + dataSize - BLOCK_SIZE, BLOCK_SIZE), dataKey, before).back());
        size -= std::min<quint64>(added, BLOCK_SIZE);
    }
    else if(!isNewest && dataSize > 0)
    {
        const quint64 used = static_cast<quint8>(tail.front()) % BLOCK_SIZE;
        size -= used > 0 ? BLOCK_SIZE - used : 0;
    }
    auto reader = std::make_unique<NPackedReader>();
    NArchiveEntry entry;
    const QFileInfo info(file->GetPath());
    entry.path = info.suffix().compare(QStringLiteral("aes"), Qt::CaseInsensitive) == 0 ? info.completeBaseName() : info.fileName() + QStringLiteral(".decrypted");
    entry.size = static_cast<qint64>(size);
    entry.isEncrypted = true;
    reader->AddFile(std::move(entry), size, std::nullopt, [file, pos, dataSize, dataKey, dataStart, expected = tail.right(static_cast<qsizetype>(HASH_SIZE))]
                    {
                        NSourcePtr source = std::make_unique<NChainSource>(std::make_unique<NSignedSource>(std::make_unique<NFileSource>(file, pos, dataSize), dataSize, dataKey, expected), dataKey, dataStart);
                        return source;
                    });
    return reader;
}

}
