#include "NOodleDecoder.h"

#include "NOodleArray.h"
#include "NOodleChunk.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCK_SIZE = 256 * 1024;
constexpr size_t CHUNK_SIZE = 128 * 1024;
constexpr quint8 LZNA = 5;
constexpr quint8 KRAKEN = 6;
constexpr quint8 MERMAID = 10;
constexpr quint8 BITKNIT = 11;
constexpr quint8 LEVIATHAN = 12;

}

std::vector<quint8> NOodleDecoder::Unpack(std::span<const quint8> packed, size_t size)
{
    // Every block has a header, so a small input cannot ask for much memory.
    constexpr size_t MIN_BLOCK_SIZE = 2;
    if(size / BLOCK_SIZE > packed.size() / MIN_BLOCK_SIZE)
    {
        ThrowDamaged();
    }
    NOodleInput input(packed);
    std::vector<quint8> out(size + NOodleOutput::SLACK);
    size_t start = 0;
    for(size_t position = 0; position < size;)
    {
        const size_t end = std::min(size, position + BLOCK_SIZE);
        const NHeader header = ReadHeader(input);
        if(header.isRestart)
        {
            start = position;
        }
        if(header.isStored)
        {
            std::ranges::copy(input.Take(end - position), out.begin() + static_cast<qptrdiff>(position));
        }
        else
        {
            static_cast<void>(UnpackBlock(input, header, out.data(), start, position, end, true));
        }
        position = end;
    }
    out.resize(size);
    return out;
}

std::vector<quint8> NOodleDecoder::UnpackAll(std::span<const quint8> packed, size_t maxSize)
{
    NOodleInput input(packed);
    std::vector<quint8> out;
    size_t start = 0;
    size_t position = 0;
    while(!input.GetRest().empty())
    {
        if(position % BLOCK_SIZE != 0)
        {
            ThrowDamaged(); // Only the last block is shorter.
        }
        if(position >= maxSize)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const NHeader header = ReadHeader(input);
        if(header.isRestart)
        {
            start = position;
        }
        out.resize(position + BLOCK_SIZE + NOodleOutput::SLACK);
        if(header.isStored)
        {
            const std::span<const quint8> bytes = input.Take(std::min(BLOCK_SIZE, input.GetRest().size()));
            std::ranges::copy(bytes, out.begin() + static_cast<qptrdiff>(position));
            position += bytes.size();
            continue;
        }
        if(header.kind != KRAKEN)
        {
            ThrowUnsupported(QStringLiteral("Oodle"));
        }
        position = UnpackBlock(input, header, out.data(), start, position, position + BLOCK_SIZE, false);
    }
    out.resize(position);
    return out;
}

NOodleDecoder::NHeader NOodleDecoder::ReadHeader(NOodleInput& input)
{
    constexpr quint8 MAGIC_MASK = 0x3F;
    constexpr quint8 MAGIC = 0x0C;
    constexpr quint8 IS_STORED = 0x40;
    constexpr quint8 IS_RESTART = 0x80;
    constexpr quint8 HAS_CHECKSUMS = 0x80;
    constexpr quint8 KIND_MASK = 0x7F;
    const quint8 first = input.ReadU8();
    const quint8 second = input.ReadU8();
    if((first & MAGIC_MASK) != MAGIC)
    {
        ThrowDamaged();
    }
    NHeader header;
    header.kind = second & KIND_MASK;
    header.isStored = (first & IS_STORED) != 0;
    header.isRestart = (first & IS_RESTART) != 0;
    header.hasChecksums = (second & HAS_CHECKSUMS) != 0;
    if(header.kind == LZNA || header.kind == BITKNIT)
    {
        ThrowUnsupported(header.kind == LZNA ? QStringLiteral("Oodle LZNA") : QStringLiteral("Oodle BitKnit"));
    }
    if(header.kind != KRAKEN && header.kind != MERMAID && header.kind != LEVIATHAN)
    {
        ThrowDamaged();
    }
    return header;
}

size_t NOodleDecoder::UnpackBlock(NOodleInput& input, const NHeader& header, quint8* data, size_t start, size_t position, size_t end, bool isEndKnown)
{
    constexpr quint32 SIZE_MASK = 0x3FFFF;
    constexpr quint32 ONE_BYTE = 0x7FFFF; // The block is one byte many times.
    constexpr size_t CHECKSUM_SIZE = 3;
    constexpr quint32 HAS_REPEATS = 0x800000;
    constexpr quint32 CHUNK_SIZE_MASK = 0x7FFFF;
    constexpr unsigned MODE_SHIFT = 19;
    constexpr unsigned MODE_MASK = 0xF;
    const quint32 info = input.ReadBe(3);
    if((info & SIZE_MASK) == SIZE_MASK)
    {
        if(info != ONE_BYTE)
        {
            ThrowDamaged();
        }
        std::fill(data + position, data + end, input.ReadU8());
        return end;
    }
    if(header.hasChecksums)
    {
        static_cast<void>(input.Take(CHECKSUM_SIZE));
    }
    NOodleInput block(input.Take((info & SIZE_MASK) + 1));
    if(block.GetRest().size() == end - position)
    {
        std::ranges::copy(block.GetRest(), data + position);
        return end;
    }
    while(position < end && (isEndKnown || !block.GetRest().empty()))
    {
        size_t size = std::min(CHUNK_SIZE, end - position);
        NOodleInput chunk = block;
        const quint32 chunkInfo = chunk.ReadBe(3);
        if((chunkInfo & HAS_REPEATS) == 0)
        {
            // Only an array, and the header is its own.
            const NOodleArray::NBytes bytes = NOodleArray::Read(block, size);
            if(bytes.size() != size && isEndKnown)
            {
                ThrowDamaged();
            }
            size = bytes.size();
            std::ranges::copy(bytes, data + position);
            position += size;
            continue;
        }
        block = chunk;
        const size_t packedSize = chunkInfo & CHUNK_SIZE_MASK;
        const unsigned mode = chunkInfo >> MODE_SHIFT & MODE_MASK;
        const std::span<const quint8> bytes = block.Take(packedSize);
        if(packedSize == size && mode == 0)
        {
            std::ranges::copy(bytes, data + position);
        }
        else if(packedSize < size)
        {
            NOodleOutput out(data, start, position, position + size);
            switch(header.kind)
            {
            case KRAKEN:
                NOodleChunk::UnpackKraken(NOodleInput(bytes), out, mode, isEndKnown);
                size = out.GetPosition();
                break;
            case MERMAID:
                NOodleChunk::UnpackMermaid(NOodleInput(bytes), out, mode);
                break;
            default:
                NOodleChunk::UnpackLeviathan(NOodleInput(bytes), out, mode);
            }
        }
        else
        {
            ThrowDamaged();
        }
        position += size;
    }
    if(!block.GetRest().empty())
    {
        ThrowDamaged();
    }
    return position;
}

}
