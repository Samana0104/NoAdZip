#include "NLzBitmapBlock.h"

#include "NArchiveError.h"

// The format is known from libzbitmap (MIT license, see Licenses/THIRD_PARTY_NOTICES.txt).

namespace NoAdZip
{

namespace
{

constexpr size_t BASE_HEADER = 6;

// How 8 bytes are made
struct NPattern
{
    quint8 newBytes = 0;     // one bit for each byte
    quint8 distanceSize = 0; // how many bytes the new distance has. 0: the last one again
};

quint32 ReadThree(std::span<const quint8> data, size_t pos)
{
    if(pos + 3 > data.size())
    {
        ThrowDamaged();
    }
    return data[pos] | quint32{ data[pos + 1] } << 8 | quint32{ data[pos + 2] } << 16;
}

// Reads the parts of one chunk, which lie one after another.
class NChunk final
{
public:
    explicit NChunk(std::span<const quint8> data)
        : data(data)
        , distances(ReadThree(data, BASE_HEADER))
        , patterns(ReadThree(data, BASE_HEADER + 3))
        , codes(size_t{ ReadThree(data, BASE_HEADER + 6) } * 2)
    {
        // The most common patterns are at the end, with 10 bits each.
        constexpr size_t TABLE_SIZE = 17;
        constexpr quint8 MAX_DISTANCE_SIZE = 2;
        if(data.size() < TABLE_SIZE + this->literals)
        {
            ThrowDamaged();
        }
        const std::span<const quint8> table = data.last(TABLE_SIZE);
        size_t bit = 0;
        const auto read = [&table, &bit](const int count)
        {
            quint8 value = 0;
            for(int index = 0; index < count; index++)
            {
                value = static_cast<quint8>(value | (table[bit / 8] >> (bit % 8) & 1) << index);
                bit++;
            }
            return value;
        };
        for(NPattern& pattern : this->common)
        {
            pattern.newBytes = read(8);
            pattern.distanceSize = read(2);
            if(pattern.distanceSize > MAX_DISTANCE_SIZE)
            {
                ThrowDamaged();
            }
        }
    }

    void Unpack(std::span<quint8> out, size_t& pos, const size_t end)
    {
        constexpr size_t LAST_GROUP = 8;
        constexpr quint8 REPEAT = 0xF;
        constexpr size_t MIN_REPEAT = 4;
        while(pos < end)
        {
            const quint8 code = ReadCode();
            size_t count = 1;
            if(end - pos > LAST_GROUP && PeekCode() == REPEAT)
            {
                count = MIN_REPEAT;
                quint8 more = ReadCode();
                while(more == REPEAT)
                {
                    more = ReadCode();
                    count += more;
                }
            }
            for(size_t index = 0; index < count; index++)
            {
                Apply(ReadPattern(code), out, pos, end);
            }
        }
    }

private:
    [[nodiscard]] quint8 PeekCode() const
    {
        if(this->codes / 2 >= this->data.size())
        {
            ThrowDamaged();
        }
        return this->codes % 2 == 0 ? this->data[this->codes / 2] & 0xF : this->data[this->codes / 2] >> 4;
    }

    [[nodiscard]] quint8 ReadCode()
    {
        const quint8 code = PeekCode();
        this->codes++;
        return code;
    }

    [[nodiscard]] quint8 ReadByte(size_t& place) const
    {
        if(place >= this->data.size())
        {
            ThrowDamaged();
        }
        return this->data[place++];
    }

    [[nodiscard]] NPattern ReadPattern(const quint8 code)
    {
        constexpr quint8 FIRST_COMMON = 3;
        NPattern pattern;
        if(code >= FIRST_COMMON)
        {
            if(code - FIRST_COMMON >= static_cast<int>(this->common.size()))
            {
                ThrowDamaged();
            }
            pattern = this->common[code - FIRST_COMMON];
        }
        else
        {
            pattern = { ReadByte(this->patterns), code };
        }
        return pattern;
    }

    void Apply(const NPattern& pattern, std::span<quint8> out, size_t& pos, const size_t end)
    {
        if(pattern.distanceSize > 0)
        {
            this->distance = ReadByte(this->distances);
            this->distance |= pattern.distanceSize > 1 ? size_t{ ReadByte(this->distances) } << 8 : 0;
        }
        if(this->distance == 0)
        {
            ThrowDamaged();
        }
        for(int bit = 0; bit < 8 && pos < end; bit++)
        {
            if((pattern.newBytes >> bit & 1) != 0)
            {
                out[pos] = ReadByte(this->literals);
            }
            else if(this->distance <= pos)
            {
                out[pos] = out[pos - this->distance];
            }
            else
            {
                ThrowDamaged();
            }
            pos++;
        }
    }

    std::span<const quint8> data;
    size_t literals = BASE_HEADER + 9;
    size_t distances;
    size_t patterns;
    size_t codes; // in half bytes
    size_t distance = 8;
    std::array<NPattern, 12> common;
};

}

void NLzBitmapBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr std::array<quint8, 4> MAGIC{ 'Z', 'B', 'M', 0x09 };
    constexpr size_t MAX_CHUNK = 0x8000;
    if(packed.size() < MAGIC.size() || !std::ranges::equal(packed.first(MAGIC.size()), MAGIC))
    {
        ThrowDamaged();
    }
    packed = packed.subspan(MAGIC.size());
    size_t pos = 0;
    while(pos < out.size())
    {
        const size_t packedSize = ReadThree(packed, 0);
        const size_t size = ReadThree(packed, 3);
        if(packedSize < BASE_HEADER || packedSize > packed.size() || size == 0 || size > std::min(MAX_CHUNK, out.size() - pos))
        {
            ThrowDamaged();
        }
        const std::span<const quint8> chunk = packed.first(packedSize);
        if(packedSize == size + BASE_HEADER)
        {
            std::ranges::copy(chunk.subspan(BASE_HEADER), out.begin() + static_cast<ptrdiff_t>(pos));
            pos += size;
        }
        else
        {
            NChunk(chunk).Unpack(out, pos, pos + size);
        }
        packed = packed.subspan(packedSize);
    }
}

}
