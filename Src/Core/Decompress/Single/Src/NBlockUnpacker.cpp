#include "NBlockUnpacker.h"

#include "NArchiveError.h"
#include "NInflateDecoder.h"
#include "NLz4Decoder.h"
#include "NLzmaDecoder.h"
#include "NLzoBlock.h"
#include "NMemorySource.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

using NBlock = NBlockUnpacker::NBlock;

[[nodiscard]] QByteArray ToBytes(std::span<const quint8> data)
{
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

[[nodiscard]] NBlock ReadSource(NByteSource& source, size_t maxSize)
{
    NBlock data(maxSize);
    data.resize(source.ReadFully(data.data(), maxSize));
    return data;
}

[[nodiscard]] NBlock UnpackLzma(std::span<const quint8> packed, size_t maxSize)
{
    if(packed.empty())
    {
        ThrowDamaged();
    }
    const NLzmaProps props = NLzmaProps::FromByte(static_cast<quint8>(~packed[0]));
    // The first byte of a normal stream is always zero.
    QByteArray stream = ToBytes(packed);
    stream[0] = 0;
    const quint32 dictionarySize = static_cast<quint32>(std::max<size_t>(maxSize, NLzmaDecoder::MIN_DICTIONARY_SIZE));
    NLzmaDecoder decoder(MakeInput(std::make_unique<NMemorySource>(stream)), props, dictionarySize, maxSize);
    NBlock data = ReadSource(decoder, maxSize);
    return data;
}

[[nodiscard]] NBlock UnpackLzjb(std::span<const quint8> packed, size_t maxSize)
{
    constexpr int FLAG_COUNT = 8;
    constexpr int LENGTH_SHIFT = 2;
    constexpr size_t MIN_MATCH = 3;
    constexpr size_t DISTANCE_MASK = 0x3FF;
    NBlock data;
    data.reserve(maxSize);
    size_t pos = 0;
    const auto next = [&packed, &pos]
    {
        if(pos == packed.size())
        {
            ThrowDamaged();
        }
        return packed[pos++];
    };
    while(data.size() < maxSize && pos < packed.size())
    {
        const quint8 flags = next();
        for(int bit = 0; bit < FLAG_COUNT && data.size() < maxSize; bit++)
        {
            const quint8 first = next();
            if(((flags >> bit) & 1) == 0)
            {
                data.push_back(first);
                continue;
            }
            const size_t distance = ((size_t{ first } << 8) | next()) & DISTANCE_MASK;
            const size_t length = std::min((first >> LENGTH_SHIFT) + MIN_MATCH, maxSize - data.size());
            if(distance == 0 || distance > data.size())
            {
                ThrowDamaged();
            }
            for(size_t index = 0; index < length; index++)
            {
                data.push_back(data[data.size() - distance]);
            }
        }
    }
    return data;
}

[[nodiscard]] NBlock UnpackZeroRuns(std::span<const quint8> packed, size_t maxSize)
{
    constexpr size_t MAX_LITERALS = 64;
    NBlock data;
    data.reserve(maxSize);
    size_t pos = 0;
    while(data.size() < maxSize && pos < packed.size())
    {
        const size_t length = size_t{ packed[pos++] } + 1;
        const size_t left = maxSize - data.size();
        if(length > MAX_LITERALS)
        {
            data.resize(data.size() + std::min(length - MAX_LITERALS, left));
            continue;
        }
        const size_t count = std::min(length, left);
        if(count > packed.size() - pos)
        {
            ThrowDamaged();
        }
        const std::span<const quint8> literals = packed.subspan(pos, count);
        data.insert(data.end(), literals.begin(), literals.end());
        pos += count;
    }
    return data;
}

[[nodiscard]] NBlock UnpackZstd(QByteArray packed, size_t maxSize)
{
    NZstdDecoder decoder(MakeInput(std::make_unique<NMemorySource>(std::move(packed))), false);
    NBlock data = ReadSource(decoder, maxSize);
    return data;
}

}

NBlock NBlockUnpacker::Unpack(NBlockMethod method, std::span<const quint8> packed, size_t maxSize)
{
    constexpr size_t ZLIB_HEADER_SIZE = 2;
    NBlock data;
    switch(method)
    {
    case NBlockMethod::STORED:
        data.assign(packed.begin(), packed.begin() + static_cast<ptrdiff_t>(std::min(packed.size(), maxSize)));
        break;
    case NBlockMethod::ZLIB:
    case NBlockMethod::DEFLATE:
    {
        const size_t headerSize = method == NBlockMethod::ZLIB ? std::min(ZLIB_HEADER_SIZE, packed.size()) : 0;
        NInflateDecoder decoder(MakeInput(std::make_unique<NMemorySource>(ToBytes(packed.subspan(headerSize)))));
        data = ReadSource(decoder, maxSize);
        break;
    }
    case NBlockMethod::LZ4:
        data = NLz4Decoder::UnpackBlock(packed, maxSize, true);
        break;
    case NBlockMethod::LZO:
    case NBlockMethod::LZO_RUNS:
        data.resize(maxSize);
        data.resize(NLzoBlock::Unpack(packed, data, method == NBlockMethod::LZO_RUNS));
        break;
    case NBlockMethod::ZSTD:
        data = UnpackZstd(ToBytes(packed), maxSize);
        break;
    case NBlockMethod::ZSTD_BARE:
        data = UnpackZstd(QByteArrayLiteral("\x28\xB5\x2F\xFD") + ToBytes(packed), maxSize);
        break;
    case NBlockMethod::LZMA_MICRO:
        data = UnpackLzma(packed, maxSize);
        break;
    case NBlockMethod::LZJB:
        data = UnpackLzjb(packed, maxSize);
        break;
    case NBlockMethod::ZERO_RUNS:
        data = UnpackZeroRuns(packed, maxSize);
        break;
    }
    return data;
}

NBlock NBlockUnpacker::UnpackAll(NBlockMethod method, std::span<const quint8> packed, size_t size)
{
    NBlock data = Unpack(method, packed, size);
    if(data.size() != size)
    {
        ThrowDamaged();
    }
    return data;
}

}
