#include "NUnrealBlock.h"

#include <QtEndian>

#include "NFileSource.h"
#include "NGamePack.h"
#include "NGzipDecoder.h"
#include "NLz4Decoder.h"
#include "NNameDecoder.h"
#include "NOodleDecoder.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

class NEcbSource final : public NByteSource
{
public:
    NEcbSource(NSourcePtr source, const QByteArray& key)
        : source(std::move(source))
        , aes(key)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->available)
        {
            this->available = this->source->ReadFully(this->buffer.data(), this->buffer.size());
            this->position = 0;
            NUnrealBlock::Decrypt(this->aes, this->buffer.data(), this->available);
        }
        const size_t count = std::min(size, this->available - this->position);
        std::memcpy(out, this->buffer.data() + this->position, count);
        this->position += count;
        return count;
    }

private:
    static constexpr size_t BUFFER_SIZE = 64 * 1024;

    NSourcePtr source;
    NAes aes;
    std::vector<quint8> buffer = std::vector<quint8>(BUFFER_SIZE);
    size_t position = 0;
    size_t available = 0;
};

}

NUnrealMethod NUnrealBlock::GetMethod(const QByteArray& name)
{
    struct NName
    {
        QByteArrayView name;
        NUnrealMethod method;
    };
    static constexpr std::array NAMES{
        NName{ "zlib", NUnrealMethod::ZLIB }, NName{ "gzip", NUnrealMethod::GZIP }, NName{ "lz4", NUnrealMethod::LZ4 },
        NName{ "zstd", NUnrealMethod::ZSTD }, NName{ "oodle", NUnrealMethod::OODLE }
    };
    const QByteArray lower = name.toLower();
    const auto found = std::ranges::find(NAMES, QByteArrayView(lower), &NName::name);
    return found == NAMES.end() ? NUnrealMethod::UNKNOWN : found->method;
}

void NUnrealBlock::Decrypt(const NAes& aes, quint8* data, size_t size)
{
    for(size_t position = 0; position + NBlockCipher::BLOCK_SIZE <= size; position += NBlockCipher::BLOCK_SIZE)
    {
        std::array<NBlockCipher::NBlock, 1> block;
        NBlockCipher::NBlock previous{};
        std::memcpy(block.data(), data + position, NBlockCipher::BLOCK_SIZE);
        aes.DecryptChain(block, previous);
        std::memcpy(data + position, block.data(), NBlockCipher::BLOCK_SIZE);
    }
}

NSourcePtr NUnrealBlock::OpenEncrypted(NSourcePtr source, const QByteArray& key)
{
    NSourcePtr plain = std::make_unique<NEcbSource>(std::move(source), key);
    return plain;
}

NBlockSource::NBlock NUnrealBlock::Unpack(const NFileReaderPtr& file, const NExtent& place, NUnrealMethod method, const QByteArray& key, size_t size)
{
    if(place.size > MAX_SIZE || size > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NSourcePtr source = std::make_unique<NFileSource>(file, place.offset, key.isEmpty() ? place.size : Align(place.size));
    if(!key.isEmpty())
    {
        source = OpenEncrypted(std::move(source), key);
    }
    NBlockSource::NBlock block;
    if(method == NUnrealMethod::LZ4 || method == NUnrealMethod::OODLE)
    {
        std::vector<quint8> packed(static_cast<size_t>(place.size));
        source->ReadExact(packed.data(), packed.size());
        block = method == NUnrealMethod::LZ4 ? NLz4Decoder::UnpackBlock(packed, size) : NOodleDecoder::Unpack(packed, size);
        return block;
    }
    switch(method)
    {
    case NUnrealMethod::STORED:
        break;
    case NUnrealMethod::ZLIB:
        source = NGamePack::OpenZlib(std::move(source));
        break;
    case NUnrealMethod::GZIP:
        source = std::make_unique<NGzipDecoder>(MakeInput(std::move(source)));
        break;
    case NUnrealMethod::ZSTD:
        source = std::make_unique<NZstdDecoder>(MakeInput(std::move(source)));
        break;
    default:
        ThrowUnsupported(QStringLiteral("Unreal Engine"));
    }
    block.resize(size);
    source->ReadExact(block.data(), block.size());
    return block;
}

QByteArray NUnrealBlock::FindKey(const NFileReader& file, const NExtent& list)
{
    constexpr quint64 MAX_START_SIZE = 64 * 1024;
    const QByteArray start = file.ReadBlock(list.offset, std::min(list.size, MAX_START_SIZE) / NBlockCipher::BLOCK_SIZE * NBlockCipher::BLOCK_SIZE);
    for(const QByteArray& key : file.GetKeys(KEY_NAME, KEY_SIZE))
    {
        QByteArray plain = start;
        Decrypt(NAes(key), reinterpret_cast<quint8*>(plain.data()), static_cast<size_t>(plain.size()));
        if(IsListStart(plain))
        {
            return key;
        }
    }
    ThrowWrongKey(KEY_NAME);
}

bool NUnrealBlock::IsListStart(const QByteArray& plain)
{
    bool isStart = false;
    if(plain.size() >= static_cast<qsizetype>(sizeof(quint32)))
    {
        const qint64 size = qFromLittleEndian<qint32>(plain.constData());
        const qint64 letterSize = size < 0 ? 2 : 1;
        const qint64 end = static_cast<qint64>(sizeof(quint32)) + std::abs(size) * letterSize;
        isStart = size != 0 && end <= plain.size() && plain.at(end - 1) == '\0' && plain.at(end - letterSize) == '\0';
        for(qint64 position = sizeof(quint32); isStart && letterSize == 1 && position < end - 1; position++)
        {
            isStart = static_cast<quint8>(plain.at(position)) >= 0x20;
        }
    }
    return isStart;
}

QString NUnrealBlock::ReadText(NByteParser& bytes)
{
    constexpr qint64 MAX_SIZE = 65536;
    const qint64 size = static_cast<qint32>(bytes.ReadLe32());
    if(size > MAX_SIZE || size < -MAX_SIZE)
    {
        ThrowDamaged();
    }
    QString text;
    if(size < 0)
    {
        text = NNameDecoder::DecodeUtf16(bytes.ReadBytes(static_cast<quint64>(-size) * 2));
        text = text.section(QChar(QChar::Null), 0, 0);
    }
    else
    {
        text = QString::fromUtf8(NGamePack::ReadName(bytes, static_cast<quint64>(size)));
    }
    return text;
}

QString NUnrealBlock::GetFolder(const QString& mountPoint)
{
    const bool isRoot = mountPoint.isEmpty() || QString(mountPoint).remove(QLatin1Char('.')).remove(QLatin1Char('/')).isEmpty();
    const QString folder = isRoot ? QString() : NGamePack::CleanPath(mountPoint) + QLatin1Char('/');
    return folder;
}

}
