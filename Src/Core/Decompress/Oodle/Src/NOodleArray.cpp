#include "NOodleArray.h"

#include "NOodleHuffman.h"
#include "NOodleStates.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 8;

enum class NKind : quint8
{
    STORED = 0,
    STATES = 1,
    HUFFMAN = 2,
    RUNS = 3,
    SPLIT_HUFFMAN = 4,
    PARTS = 5
};

// Writes bytes and throws DAMAGED if there is no room left.
class NFiller final
{
public:
    explicit NFiller(std::span<quint8> out)
        : out(out)
    {
    }

    [[nodiscard]] std::span<quint8> Take(size_t size)
    {
        if(size > this->out.size())
        {
            ThrowDamaged();
        }
        const std::span<quint8> bytes = this->out.first(size);
        this->out = this->out.subspan(size);
        return bytes;
    }

    void Copy(std::span<const quint8> bytes)
    {
        std::ranges::copy(bytes, Take(bytes.size()).begin());
    }

    void Fill(quint8 value, size_t size)
    {
        std::ranges::fill(Take(size), value);
    }

    [[nodiscard]] bool IsFull() const
    {
        return this->out.empty();
    }

private:
    std::span<quint8> out;
};

}

NOodleArray::NBytes NOodleArray::Read(NOodleInput& input, size_t maxSize)
{
    NBytes bytes = Read(input, maxSize, 0);
    return bytes;
}

std::vector<NOodleArray::NBytes> NOodleArray::ReadSeveral(NOodleInput& input, size_t count, size_t maxSize)
{
    std::vector<NBytes> arrays = ReadSeveral(input, count, maxSize, 0);
    return arrays;
}

NOodleArray::NBytes NOodleArray::Read(NOodleInput& input, size_t maxSize, int depth)
{
    constexpr quint8 IS_SHORT = 0x80;
    constexpr quint32 STORED_MASK = 0xFFF;
    constexpr quint32 SHORT_MASK = 0x3FF;
    constexpr unsigned SHORT_BITS = 10;
    constexpr quint32 LONG_MASK = 0x3FFFF;
    constexpr unsigned LONG_BITS = 18;
    constexpr quint8 KIND_MASK = 7;
    const quint8 first = input.Peek();
    const NKind kind = static_cast<NKind>(first >> 4 & KIND_MASK);
    const bool isShort = (first & IS_SHORT) != 0;
    if(kind == NKind::STORED)
    {
        const size_t size = isShort ? input.ReadBe(2) & STORED_MASK : input.ReadBe(3);
        if(size > maxSize)
        {
            ThrowDamaged();
        }
        const std::span<const quint8> bytes = input.Take(size);
        return NBytes(bytes.begin(), bytes.end());
    }
    size_t packedSize = 0;
    size_t size = 0;
    if(isShort)
    {
        const quint32 sizes = input.ReadBe(3);
        packedSize = sizes & SHORT_MASK;
        size = packedSize + (sizes >> SHORT_BITS & SHORT_MASK) + 1;
    }
    else
    {
        const quint32 high = input.ReadU8();
        const quint32 sizes = input.ReadBe(4);
        packedSize = sizes & LONG_MASK;
        size = ((sizes >> LONG_BITS | high << (32 - LONG_BITS)) & LONG_MASK) + 1;
    }
    if(size > maxSize || packedSize >= size || depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const std::span<const quint8> packed = input.Take(packedSize);
    NBytes out(size);
    switch(kind)
    {
    case NKind::STATES:
        NOodleStates::Unpack(packed, out);
        break;
    case NKind::HUFFMAN:
        NOodleHuffman::Unpack(packed, out, false);
        break;
    case NKind::SPLIT_HUFFMAN:
        NOodleHuffman::Unpack(packed, out, true);
        break;
    case NKind::RUNS:
        ReadRuns(packed, out, depth + 1);
        break;
    case NKind::PARTS:
        ReadParts(packed, out, depth + 1);
        break;
    default:
        ThrowDamaged();
    }
    return out;
}

// Commands come from the end, and the bytes that they copy come from the front.
void NOodleArray::ReadRuns(std::span<const quint8> packed, std::span<quint8> out, int depth)
{
    constexpr unsigned SHORT_FIRST = 0x30;
    constexpr unsigned MIXED_FIRST = 0x10;
    constexpr unsigned RUN_FIRST = 9;
    constexpr unsigned NEW_BYTE = 1;
    constexpr size_t MAX_COMMANDS = 1024 * 1024;
    NOodleInput input(packed);
    if(packed.size() == 1)
    {
        std::ranges::fill(out, packed.front());
        return;
    }
    NBytes commands;
    if(input.Peek() != 0)
    {
        commands = Read(input, MAX_COMMANDS, depth); // The first ones are packed once more.
    }
    else
    {
        static_cast<void>(input.Take(1));
    }
    const std::span<const quint8> rest = input.GetRest();
    commands.insert(commands.end(), rest.begin(), rest.end());

    std::span<const quint8> left = commands;
    NFiller filler(out);
    quint8 value = 0;
    const auto takeFront = [&left](size_t size)
    {
        if(size > left.size())
        {
            ThrowDamaged();
        }
        const std::span<const quint8> bytes = left.first(size);
        left = left.subspan(size);
        return bytes;
    };
    const auto takeLong = [&left]
    {
        if(left.size() < 2)
        {
            ThrowDamaged();
        }
        const unsigned number = qFromLittleEndian<quint16>(left.data() + left.size() - 2);
        left = left.first(left.size() - 2);
        return number;
    };
    while(!left.empty())
    {
        const unsigned command = left.back();
        if(command == 0 || command >= SHORT_FIRST)
        {
            left = left.first(left.size() - 1);
            filler.Copy(takeFront(~command & 0xF));
            filler.Fill(value, command >> 4);
        }
        else if(command >= MIXED_FIRST)
        {
            const unsigned number = takeLong() - (MIXED_FIRST << 8);
            filler.Copy(takeFront(number & 0x3F));
            filler.Fill(value, number >> 6);
        }
        else if(command >= RUN_FIRST)
        {
            constexpr size_t STEP = 128;
            filler.Fill(value, (takeLong() - (RUN_FIRST << 8) + 1) * STEP);
        }
        else if(command == NEW_BYTE)
        {
            left = left.first(left.size() - 1);
            value = takeFront(1).front();
        }
        else
        {
            constexpr size_t STEP = 64;
            filler.Copy(takeFront((takeLong() - (2U << 8) + 1) * STEP));
        }
    }
    if(!filler.IsFull())
    {
        ThrowDamaged();
    }
}

void NOodleArray::ReadParts(std::span<const quint8> packed, std::span<quint8> out, int depth)
{
    constexpr quint8 IS_SHARED = 0x80;
    NOodleInput input(packed);
    NFiller filler(out);
    if(input.Peek() & IS_SHARED)
    {
        filler.Copy(ReadSeveral(input, 1, out.size(), depth).front());
    }
    else
    {
        const quint8 count = input.ReadU8();
        for(quint8 index = 0; index < count; index++)
        {
            filler.Copy(Read(input, out.size(), depth));
        }
    }
    if(!filler.IsFull() || !input.GetRest().empty())
    {
        ThrowDamaged();
    }
}

// The arrays are made of pieces of other arrays, which hold bytes that are alike. A list says which piece comes next.
std::vector<NOodleArray::NBytes> NOodleArray::ReadSeveral(NOodleInput& input, size_t count, size_t maxSize, int depth)
{
    constexpr quint8 IS_SHARED = 0x80;
    constexpr quint8 COUNT_MASK = 0x3F;
    constexpr quint32 HAS_COMMON_LIST = 0x8000; // the widths are in the same bytes as the sources
    constexpr quint32 SIZE_MASK = 0x3FFF;
    constexpr quint8 MAX_WIDTH = 16;
    const quint8 first = input.ReadU8();
    if(!(first & IS_SHARED))
    {
        ThrowDamaged();
    }
    const size_t sourceCount = first & COUNT_MASK;
    std::vector<NBytes> arrays;
    if(sourceCount == 0)
    {
        size_t left = maxSize;
        for(size_t index = 0; index < count; index++)
        {
            arrays.push_back(Read(input, left, depth));
            left -= arrays.back().size();
        }
        return arrays;
    }
    std::vector<NBytes> sources;
    size_t total = 0;
    for(size_t index = 0; index < sourceCount; index++)
    {
        sources.push_back(Read(input, maxSize - total, depth));
        total += sources.back().size();
    }

    const quint32 listInfo = input.ReadLe(2);
    const bool hasCommonList = (listInfo & HAS_COMMON_LIST) != 0;
    NBytes order = Read(input, total + count, depth);
    if(order.size() <= count || order.back() != 0)
    {
        ThrowDamaged();
    }
    NBytes widths;
    if(hasCommonList)
    {
        widths = order;
        for(size_t index = 0; index < order.size(); index++)
        {
            widths[index] >>= 4;
            order[index] &= 0xF;
        }
        if(order.back() != 0)
        {
            ThrowDamaged();
        }
    }
    else
    {
        widths = Read(input, order.size() - count, depth);
        if(widths.size() != order.size() - count)
        {
            ThrowDamaged();
        }
    }
    const std::span<const quint8> numbers = input.Take(listInfo & SIZE_MASK);
    NOodleBits<false> front(numbers);
    NOodleBits<true> back(numbers);
    std::vector<size_t> sizes;
    for(const quint8 width : widths)
    {
        if(width > MAX_WIDTH)
        {
            ThrowDamaged();
        }
        const quint32 low = sizes.size() % 2 == 0 ? front.Read(width) : back.Read(width);
        sizes.push_back((size_t{ 1 } << width) + low);
    }

    std::vector<std::span<const quint8>> left(sources.begin(), sources.end());
    size_t piece = 0;
    NBytes current;
    for(const quint8 source : order)
    {
        if(source == 0)
        {
            arrays.push_back(std::move(current));
            current.clear();
            piece += hasCommonList ? 1 : 0;
            continue;
        }
        if(source > sourceCount || piece >= sizes.size() || sizes[piece] > left[source - 1].size())
        {
            ThrowDamaged();
        }
        const std::span<const quint8> bytes = left[source - 1].first(sizes[piece]);
        left[source - 1] = left[source - 1].subspan(sizes[piece]);
        current.insert(current.end(), bytes.begin(), bytes.end());
        piece++;
    }
    const bool isComplete = std::ranges::all_of(left, [](std::span<const quint8> bytes)
                                                {
                                                    return bytes.empty();
                                                });
    if(arrays.size() != count || piece != sizes.size() || !isComplete)
    {
        ThrowDamaged();
    }
    return arrays;
}

}
