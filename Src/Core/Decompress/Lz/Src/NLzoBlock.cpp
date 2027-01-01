#include "NLzoBlock.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

class NLzoReader final
{
public:
    explicit NLzoReader(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] quint8 ReadU8()
    {
        if(this->pos == this->data.size())
        {
            ThrowDamaged();
        }
        return this->data[this->pos++];
    }

    [[nodiscard]] quint32 ReadLe16()
    {
        const quint32 low = ReadU8();
        return low | (static_cast<quint32>(ReadU8()) << 8);
    }

    // Returns 0 if there are not enough bytes.
    [[nodiscard]] quint32 PeekLe16() const
    {
        return this->data.size() - this->pos < 2 ? 0U : this->data[this->pos] | (static_cast<quint32>(this->data[this->pos + 1]) << 8);
    }

    // The rest of a length whose bits in the instruction are all zero: each zero byte adds 255.
    [[nodiscard]] size_t ReadLongLength()
    {
        constexpr size_t ZERO_VALUE = 255;
        size_t length = 0;
        quint8 value = ReadU8();
        while(value == 0)
        {
            length += ZERO_VALUE;
            value = ReadU8();
        }
        return length + value;
    }

    [[nodiscard]] std::span<const quint8> ReadBytes(size_t size)
    {
        if(size > this->data.size() - this->pos)
        {
            ThrowDamaged();
        }
        const std::span<const quint8> bytes = this->data.subspan(this->pos, size);
        this->pos += size;
        return bytes;
    }

private:
    std::span<const quint8> data;
    size_t pos = 0;
};

}

size_t NLzoBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out, bool hasRuns)
{
    constexpr quint8 FIRST_LITERALS = 17;
    constexpr size_t LONG_LITERALS = 4; // a state: more than three literals came before
    NLzoReader reader(packed);
    size_t pos = 0;
    const auto copyLiterals = [&](size_t size)
    {
        const std::span<const quint8> bytes = reader.ReadBytes(size);
        if(size > out.size() - pos)
        {
            ThrowDamaged();
        }
        std::ranges::copy(bytes, out.begin() + static_cast<ptrdiff_t>(pos));
        pos += size;
    };

    // The number of literals before an instruction changes what small instructions mean.
    size_t state = 0;
    quint8 code = reader.ReadU8();
    if(hasRuns && code == FIRST_LITERALS)
    {
        hasRuns = reader.ReadU8() != 0; // the version
        code = reader.ReadU8();
    }
    else
    {
        hasRuns = false;
    }
    if(code > FIRST_LITERALS)
    {
        const size_t size = code - size_t{ FIRST_LITERALS };
        copyLiterals(size);
        state = std::min(size, LONG_LITERALS);
        code = reader.ReadU8();
    }
    while(true)
    {
        size_t length = 0;
        size_t distance = 0;
        size_t nextLiterals = code & 3;
        if(code >= 64)
        {
            length = code >= 128 ? 5 + ((code >> 5) & 3) : 3 + ((code >> 5) & 1);
            distance = (static_cast<size_t>(reader.ReadU8()) << 3) + ((code >> 2) & 7) + 1;
        }
        else if(code >= 32)
        {
            constexpr size_t MAX_SHORT = 31;
            length = 2 + ((code & MAX_SHORT) != 0 ? code & MAX_SHORT : MAX_SHORT + reader.ReadLongLength());
            const quint32 value = reader.ReadLe16();
            distance = (value >> 2) + 1;
            nextLiterals = value & 3;
        }
        else if(code >= 16)
        {
            constexpr size_t MAX_SHORT = 7;
            constexpr size_t FAR_DISTANCE = 16384;
            constexpr quint32 RUN_VALUE = 0xFFFC;
            if(hasRuns && (code & 0xF8) == 0x18 && (reader.PeekLe16() & RUN_VALUE) == RUN_VALUE)
            {
                constexpr size_t MIN_RUN = 4;
                nextLiterals = reader.ReadLe16() & 3;
                const size_t size = (code & MAX_SHORT) + (size_t{ reader.ReadU8() } << 3) + MIN_RUN;
                if(size > out.size() - pos)
                {
                    ThrowDamaged();
                }
                std::ranges::fill(out.subspan(pos, size), quint8{ 0 });
                pos += size;
                copyLiterals(nextLiterals);
                state = nextLiterals;
                code = reader.ReadU8();
                continue;
            }
            length = 2 + ((code & MAX_SHORT) != 0 ? code & MAX_SHORT : MAX_SHORT + reader.ReadLongLength());
            const quint32 value = reader.ReadLe16();
            distance = FAR_DISTANCE + (static_cast<size_t>(code & 8) << 11) + (value >> 2);
            nextLiterals = value & 3;
            if(distance == FAR_DISTANCE)
            {
                break; // the end
            }
        }
        else if(state == 0)
        {
            constexpr size_t MAX_SHORT = 15;
            copyLiterals(3 + (code != 0 ? code : MAX_SHORT + reader.ReadLongLength()));
            state = LONG_LITERALS;
            code = reader.ReadU8();
            continue;
        }
        else
        {
            constexpr size_t MIDDLE_DISTANCE = 2048;
            length = state == LONG_LITERALS ? 3 : 2;
            distance = (static_cast<size_t>(reader.ReadU8()) << 2) + (code >> 2) + 1 + (state == LONG_LITERALS ? MIDDLE_DISTANCE : 0);
        }

        if(distance > pos || length > out.size() - pos)
        {
            ThrowDamaged();
        }
        quint8* const target = out.data() + pos;
        if(distance >= length)
        {
            std::memcpy(target, target - distance, length);
        }
        else
        {
            for(size_t index = 0; index < length; index++)
            {
                target[index] = *(target + index - distance);
            }
        }
        pos += length;
        copyLiterals(nextLiterals);
        state = nextLiterals;
        code = reader.ReadU8();
    }
    return pos;
}

}
