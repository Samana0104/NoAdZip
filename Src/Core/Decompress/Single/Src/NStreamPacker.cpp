#include "NStreamPacker.h"

#include <QtEndian>

#include "NBrotliDecoder.h"
#include "NBzip2Decoder.h"
#include "NGzipDecoder.h"
#include "NLz4Decoder.h"
#include "NLzfseDecoder.h"
#include "NLzipDecoder.h"
#include "NLzmaDecoder.h"
#include "NLzopDecoder.h"
#include "NLzwDecoder.h"
#include "NPbzDecoder.h"
#include "NSnappyDecoder.h"
#include "NXzDecoder.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

// Zstandard and LZ4 files can start with frames of other data.
constexpr quint32 SKIPPABLE_MAGIC = 0x184D2A50; // the lowest 4 bits can have any value
constexpr quint32 SKIPPABLE_MASK = 0xFFFFFFF0;

// Files of the old lzma program have no magic number, so check that every field has a likely value.
bool IsLzma(const QByteArray& head)
{
    constexpr qsizetype HEADER_SIZE = 13;
    constexpr quint8 MAX_PROPS = 9 * 5 * 5;
    constexpr quint64 UNKNOWN_SIZE = ~quint64{ 0 };
    constexpr quint64 MAX_LIKELY_SIZE = 1ULL << 38;
    if(head.size() <= HEADER_SIZE || static_cast<quint8>(head.at(0)) >= MAX_PROPS || head.at(HEADER_SIZE) != '\0')
    {
        return false;
    }
    const quint32 dictionarySize = qFromLittleEndian<quint32>(head.constData() + 1);
    const quint64 size = qFromLittleEndian<quint64>(head.constData() + 5);
    // 2^n, 2^n + 2^(n-1), or the maximum
    const quint32 withoutLowest = dictionarySize & (dictionarySize - 1);
    const bool isLikelyDictionary = dictionarySize == ~quint32{ 0 } || (dictionarySize >= NLzmaDecoder::MIN_DICTIONARY_SIZE && (withoutLowest == 0 || withoutLowest == (dictionarySize ^ (withoutLowest >> 1))));
    return isLikelyDictionary && (size == UNKNOWN_SIZE || size < MAX_LIKELY_SIZE);
}

NSourcePtr OpenLzma(NInputPtr input)
{
    const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
    const quint32 dictionarySize = input->ReadLe32();
    const quint64 size = input->ReadLe64();
    const std::optional<quint64> knownSize = size == ~quint64{ 0 } ? std::nullopt : std::optional(size);
    NSourcePtr source = std::make_unique<NLzmaDecoder>(std::move(input), props, dictionarySize, knownSize);
    return source;
}

NSourcePtr OpenCompress(NInputPtr input)
{
    input->Skip(sizeof(quint16)); // magic number
    const quint8 settings = input->ReadU8();
    NSourcePtr source = std::make_unique<NLzwDecoder>(std::move(input), NLzwStyle::FromCompress(settings));
    return source;
}

// Returns the magic number of the first real frame.
quint32 GetFrameMagic(const QByteArray& head)
{
    constexpr quint64 HEADER_SIZE = 2 * sizeof(quint32);
    quint64 pos = 0;
    quint32 magic = 0;
    while(pos + HEADER_SIZE <= static_cast<quint64>(head.size()))
    {
        const char* frame = head.constData() + pos;
        magic = qFromLittleEndian<quint32>(frame);
        if((magic & SKIPPABLE_MASK) != SKIPPABLE_MAGIC)
        {
            break;
        }
        pos += HEADER_SIZE + qFromLittleEndian<quint32>(frame + sizeof(quint32));
    }
    return magic;
}

}

NPackerKind NStreamPacker::Detect(const QByteArray& head)
{
    NPackerKind kind = NPackerKind::NONE;
    const quint32 magic = GetFrameMagic(head);
    if(head.startsWith("\x1F\x8B\x08"))
    {
        kind = NPackerKind::GZIP;
    }
    else if(head.startsWith("BZh") && head.size() >= 10 && (head.mid(4, 6) == "1AY&SY" || head.mid(4, 6) == "\x17\x72\x45\x38\x50\x90"))
    {
        kind = NPackerKind::BZIP2;
    }
    else if(head.startsWith(QByteArrayView("\xFD\x37\x7A\x58\x5A\x00", 6)))
    {
        kind = NPackerKind::XZ;
    }
    else if(magic == NLzipDecoder::MAGIC)
    {
        kind = NPackerKind::LZIP;
    }
    else if(magic == NZstdDecoder::MAGIC || (magic & SKIPPABLE_MASK) == SKIPPABLE_MAGIC)
    {
        kind = NPackerKind::ZSTD;
    }
    else if(magic == NLz4Decoder::MAGIC || magic == NLz4Decoder::LEGACY_MAGIC)
    {
        kind = NPackerKind::LZ4;
    }
    else if(magic == NLzopDecoder::MAGIC)
    {
        kind = NPackerKind::LZOP;
    }
    else if(head.startsWith("\x1F\x9D"))
    {
        kind = NPackerKind::COMPRESS;
    }
    else if(NLzfseDecoder::IsMatch(head))
    {
        kind = NPackerKind::LZFSE;
    }
    else if(head.startsWith(NSnappyDecoder::MAGIC))
    {
        kind = NPackerKind::SNAPPY;
    }
    else if(NPbzDecoder::IsMatch(head))
    {
        kind = NPackerKind::PBZ;
    }
    else if(IsLzma(head))
    {
        kind = NPackerKind::LZMA;
    }
    return kind;
}

NSourcePtr NStreamPacker::Open(NPackerKind kind, NSourcePtr source)
{
    if(kind == NPackerKind::NONE)
    {
        return source;
    }
    NInputPtr input = MakeInput(std::move(source));
    NSourcePtr decoder;
    switch(kind)
    {
    case NPackerKind::NONE:
        break;
    case NPackerKind::GZIP:
        decoder = std::make_unique<NGzipDecoder>(std::move(input));
        break;
    case NPackerKind::BZIP2:
        decoder = std::make_unique<NBzip2Decoder>(std::move(input));
        break;
    case NPackerKind::XZ:
        decoder = std::make_unique<NXzDecoder>(std::move(input));
        break;
    case NPackerKind::LZMA:
        decoder = OpenLzma(std::move(input));
        break;
    case NPackerKind::LZIP:
        decoder = std::make_unique<NLzipDecoder>(std::move(input));
        break;
    case NPackerKind::ZSTD:
        decoder = std::make_unique<NZstdDecoder>(std::move(input));
        break;
    case NPackerKind::LZ4:
        decoder = std::make_unique<NLz4Decoder>(std::move(input));
        break;
    case NPackerKind::LZOP:
        decoder = std::make_unique<NLzopDecoder>(std::move(input));
        break;
    case NPackerKind::BROTLI:
        decoder = std::make_unique<NBrotliDecoder>(std::move(input));
        break;
    case NPackerKind::COMPRESS:
        decoder = OpenCompress(std::move(input));
        break;
    case NPackerKind::LZFSE:
        decoder = std::make_unique<NLzfseDecoder>(std::move(input));
        break;
    case NPackerKind::SNAPPY:
        decoder = std::make_unique<NSnappyDecoder>(std::move(input));
        break;
    case NPackerKind::PBZ:
        decoder = std::make_unique<NPbzDecoder>(std::move(input));
        break;
    }
    return decoder;
}

}
