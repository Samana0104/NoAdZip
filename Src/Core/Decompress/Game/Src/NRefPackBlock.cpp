#include "NRefPackBlock.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 MARK = 0xFB;
constexpr quint8 KIND_MASK = 0x3E;
constexpr quint8 KIND = 0x10;

}

bool NRefPackBlock::IsPacked(std::span<const quint8> data)
{
    return data.size() > 2 && data[1] == MARK && (data[0] & KIND_MASK) == KIND;
}

std::vector<quint8> NRefPackBlock::Unpack(std::span<const quint8> packed, size_t maxSize)
{
    constexpr quint8 HAS_LONG_SIZE = 0x80;
    constexpr quint8 HAS_PACKED_SIZE = 0x01;
    constexpr size_t MAX_RATIO = 1028 / 4 + 1; // the longest match for its code
    if(!IsPacked(packed))
    {
        ThrowDamaged();
    }
    size_t pos = 0;
    const auto read = [&pos, &packed]
    {
        if(pos >= packed.size())
        {
            ThrowDamaged();
        }
        return size_t{ packed[pos++] };
    };
    const size_t fields = read();
    pos++;
    const size_t sizeBytes = (fields & HAS_LONG_SIZE) != 0 ? 4 : 3;
    pos += (fields & HAS_PACKED_SIZE) != 0 ? sizeBytes : 0;
    size_t size = 0;
    for(size_t index = 0; index < sizeBytes; index++)
    {
        size = size << 8 | read();
    }
    if(size > maxSize)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(size / MAX_RATIO > packed.size())
    {
        ThrowDamaged();
    }
    std::vector<quint8> out;
    out.reserve(size);
    bool isAtEnd = false;
    while(!isAtEnd)
    {
        const size_t code = read();
        size_t plain = code & 3; // bytes as they are, in front of the match
        size_t length = 0;
        size_t distance = 0;
        if(code < 0x80)
        {
            distance = ((code & 0x60) << 3) + read() + 1;
            length = (code >> 2 & 7) + 3;
        }
        else if(code < 0xC0)
        {
            const size_t second = read();
            distance = ((second & 0x3F) << 8) + read() + 1;
            length = (code & 0x3F) + 4;
            plain = second >> 6;
        }
        else if(code < 0xE0)
        {
            const size_t second = read();
            distance = ((code & 0x10) << 12) + (second << 8) + read() + 1;
            length = ((code & 0x0C) << 6) + read() + 5;
        }
        else if(code < 0xFC)
        {
            plain = ((code & 0x1F) + 1) * 4;
        }
        else
        {
            isAtEnd = true;
        }
        if(plain > packed.size() - pos || plain + length > size - out.size())
        {
            ThrowDamaged();
        }
        out.insert(out.end(), packed.begin() + static_cast<ptrdiff_t>(pos), packed.begin() + static_cast<ptrdiff_t>(pos + plain));
        pos += plain;
        if(length > 0 && distance > out.size())
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < length; index++)
        {
            out.push_back(out[out.size() - distance]);
        }
    }
    if(out.size() != size)
    {
        ThrowDamaged();
    }
    return out;
}

}
