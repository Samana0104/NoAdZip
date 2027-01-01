#include "NLznt1Block.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_SIZE = 4096; // of the unpacked data
constexpr quint16 FLAG_PACKED = 0x8000;
constexpr quint16 SIZE_MASK = 0x0FFF;

void UnpackChunk(std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr size_t MIN_LENGTH = 3;
    size_t readPos = 0;
    size_t writePos = 0;
    while(readPos < packed.size() && writePos < out.size())
    {
        const quint8 flags = packed[readPos++];
        for(int bit = 0; bit < 8 && readPos < packed.size() && writePos < out.size(); bit++)
        {
            if((flags >> bit & 1) == 0)
            {
                out[writePos++] = packed[readPos++];
                continue;
            }
            if(readPos + sizeof(quint16) > packed.size() || writePos == 0)
            {
                ThrowDamaged();
            }
            const quint16 token = qFromLittleEndian<quint16>(packed.data() + readPos);
            readPos += sizeof(quint16);
            // The further into the chunk, the more bits belong to the distance.
            const unsigned distanceBits = std::max(4U, static_cast<unsigned>(std::bit_width(writePos - 1)));
            const unsigned lengthBits = 16 - distanceBits;
            const size_t distance = (token >> lengthBits) + size_t{ 1 };
            const size_t length = std::min((token & ((1U << lengthBits) - 1)) + MIN_LENGTH, out.size() - writePos);
            if(distance > writePos)
            {
                ThrowDamaged();
            }
            for(size_t index = 0; index < length; index++, writePos++)
            {
                out[writePos] = out[writePos - distance];
            }
        }
    }
    std::ranges::fill(out.subspan(writePos), quint8{ 0 });
}

}

void NLznt1Block::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    while(!out.empty())
    {
        const quint16 header = packed.size() < sizeof(quint16) ? 0 : qFromLittleEndian<quint16>(packed.data());
        if(header == 0)
        {
            std::ranges::fill(out, quint8{ 0 });
            break;
        }
        const size_t size = (header & SIZE_MASK) + size_t{ 1 };
        packed = packed.subspan(sizeof(quint16));
        if(size > packed.size())
        {
            ThrowDamaged();
        }
        const std::span<quint8> chunk = out.first(std::min(CHUNK_SIZE, out.size()));
        if((header & FLAG_PACKED) != 0)
        {
            UnpackChunk(packed.first(size), chunk);
        }
        else
        {
            const size_t count = std::min(size, chunk.size());
            std::ranges::copy(packed.first(count), chunk.begin());
            std::ranges::fill(chunk.subspan(count), quint8{ 0 });
        }
        packed = packed.subspan(size);
        out = out.subspan(chunk.size());
    }
}

}
