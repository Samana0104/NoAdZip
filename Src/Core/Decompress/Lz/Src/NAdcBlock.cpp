#include "NAdcBlock.h"

#include "NArchiveError.h"

namespace NoAdZip
{

void NAdcBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr quint8 FLAG_LITERALS = 0x80;
    constexpr quint8 FLAG_LONG = 0x40;
    size_t readPos = 0;
    size_t writePos = 0;
    const auto readByte = [&]
    {
        if(readPos == packed.size())
        {
            ThrowDamaged();
        }
        return size_t{ packed[readPos++] };
    };
    while(writePos < out.size())
    {
        const size_t op = readByte();
        if((op & FLAG_LITERALS) != 0)
        {
            const size_t count = (op & 0x7F) + 1;
            if(count > packed.size() - readPos || count > out.size() - writePos)
            {
                ThrowDamaged();
            }
            std::ranges::copy(packed.subspan(readPos, count), out.begin() + static_cast<ptrdiff_t>(writePos));
            readPos += count;
            writePos += count;
            continue;
        }
        const bool isLong = (op & FLAG_LONG) != 0;
        const size_t length = isLong ? (op & 0x3F) + 4 : (op >> 2 & 0xF) + 3;
        size_t distance = isLong ? readByte() : op & 3;
        distance = (distance << 8 | readByte()) + 1;
        if(distance > writePos || length > out.size() - writePos)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < length; index++, writePos++)
        {
            out[writePos] = out[writePos - distance];
        }
    }
}

}
