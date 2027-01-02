#include "NOodleChunk.h"

#include "NOodleRepeats.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned IS_ADDED = 0; // Literals are differences to the bytes at the last distance.
constexpr unsigned IS_RAW = 1;

template <typename T>
[[nodiscard]] T TakeNext(std::span<const T>& values)
{
    if(values.empty())
    {
        ThrowDamaged();
    }
    const T value = values.front();
    values = values.subspan(1);
    return value;
}

void WriteLiterals(NOodleOutput& out, std::span<const quint8>& literals, size_t count, size_t distance, unsigned mode)
{
    if(mode == IS_ADDED)
    {
        out.Add(literals, count, distance);
    }
    else
    {
        out.Copy(literals, count);
    }
}

}

void NOodleChunk::CopyFirst(NOodleInput& input, NOodleOutput& out)
{
    constexpr size_t FIRST_SIZE = 8;
    if(out.IsFirst())
    {
        std::span<const quint8> bytes = input.Take(FIRST_SIZE);
        out.Copy(bytes, FIRST_SIZE);
    }
}

void NOodleChunk::UnpackKraken(NOodleInput input, NOodleOutput& out, unsigned mode, bool isEndKnown)
{
    constexpr size_t LENGTH_LIMIT = 4; // at most one length for this many bytes
    constexpr size_t LONG_LITERALS = 3;
    constexpr size_t LONG_REPEAT = 15;
    constexpr size_t MIN_REPEAT = 2;
    constexpr size_t MIN_LONG_REPEAT = 14;
    if(mode > IS_RAW)
    {
        ThrowDamaged();
    }
    const size_t size = out.GetLeft();
    CopyFirst(input, out);
    const NOodleArray::NBytes literalBytes = NOodleArray::Read(input, size);
    const NOodleArray::NBytes commands = NOodleArray::Read(input, size);
    NOodleRepeats repeats;
    repeats.ReadDistances(input, commands.size());
    repeats.ReadLengths(input, size / LENGTH_LIMIT);
    repeats.ReadBits(input.GetRest());

    std::span<const quint8> literals = literalBytes;
    std::span<const quint32> distances = repeats.GetDistances();
    std::span<const quint32> lengths = repeats.GetLengths();
    NOodleRecent<3> recent;
    for(const quint8 command : commands)
    {
        size_t literalCount = command & 3;
        if(literalCount == LONG_LITERALS)
        {
            literalCount = TakeNext(lengths);
        }
        WriteLiterals(out, literals, literalCount, recent.GetLast(), mode);
        recent.Use(command >> 6, distances);
        const size_t repeatSize = command >> 2 & 0xF;
        out.Repeat(recent.GetLast(), repeatSize == LONG_REPEAT ? TakeNext(lengths) + MIN_LONG_REPEAT : repeatSize + MIN_REPEAT);
    }
    if(!isEndKnown)
    {
        out.SetLeft(literals.size());
    }
    if(literals.size() != out.GetLeft() || !distances.empty() || !lengths.empty())
    {
        ThrowDamaged();
    }
    WriteLiterals(out, literals, out.GetLeft(), recent.GetLast(), mode);
}

void NOodleChunk::UnpackMermaid(NOodleInput input, NOodleOutput& out, unsigned mode)
{
    constexpr size_t HALF_SIZE = 64 * 1024;
    constexpr quint32 IS_PACKED = 0xFFFF;
    constexpr unsigned FAR_COUNT_BITS = 12;
    constexpr quint32 MAX_FAR_COUNT = 4095;
    constexpr quint32 LONG_FAR = 0xC00000; // Distances from here on have one more byte.
    constexpr unsigned LONG_FAR_BITS = 22;
    if(mode > IS_RAW)
    {
        ThrowDamaged();
    }
    const size_t size = out.GetLeft();
    const size_t maxDistance = out.GetMaxDistance();
    CopyFirst(input, out);
    const NOodleArray::NBytes literalBytes = NOodleArray::Read(input, size);
    const NOodleArray::NBytes commandBytes = NOodleArray::Read(input, size);
    size_t firstCount = commandBytes.size();
    if(size > HALF_SIZE)
    {
        firstCount = input.ReadLe(2);
        if(firstCount > commandBytes.size())
        {
            ThrowDamaged();
        }
    }

    std::vector<quint32> nearDistances;
    const quint32 nearCount = input.ReadLe(2);
    if(nearCount == IS_PACKED)
    {
        const NOodleArray::NBytes high = NOodleArray::Read(input, size / 2);
        const NOodleArray::NBytes low = NOodleArray::Read(input, size / 2);
        if(high.size() != low.size())
        {
            ThrowDamaged();
        }
        nearDistances.resize(high.size());
        for(size_t index = 0; index < high.size(); index++)
        {
            nearDistances[index] = static_cast<quint32>(high[index] << 8 | low[index]);
        }
    }
    else
    {
        const std::span<const quint8> bytes = input.Take(nearCount * sizeof(quint16));
        nearDistances.resize(nearCount);
        for(size_t index = 0; index < nearCount; index++)
        {
            nearDistances[index] = qFromLittleEndian<quint16>(bytes.data() + index * sizeof(quint16));
        }
    }

    // Counted from the start of each half
    std::array<std::vector<quint32>, 2> farDistances;
    const quint32 farCounts = input.ReadLe(3);
    std::array<quint32, 2> counts = { farCounts >> FAR_COUNT_BITS, farCounts & MAX_FAR_COUNT };
    for(quint32& count : counts)
    {
        if(count == MAX_FAR_COUNT)
        {
            count = input.ReadLe(2);
        }
    }
    for(size_t half = 0; half < counts.size(); half++)
    {
        const bool hasLong = maxDistance + half * HALF_SIZE >= LONG_FAR - 1;
        for(quint32 index = 0; index < counts[half]; index++)
        {
            quint32 distance = input.ReadLe(3);
            if(hasLong && distance >= LONG_FAR)
            {
                distance += static_cast<quint32>(input.ReadU8()) << LONG_FAR_BITS;
            }
            farDistances[half].push_back(distance);
        }
    }

    const auto readLength = [&input]
    {
        constexpr quint32 MAX_SHORT = 251;
        quint32 length = input.ReadU8();
        if(length > MAX_SHORT)
        {
            length += input.ReadLe(2) * 4;
        }
        return length;
    };
    constexpr quint8 LONG_LITERALS = 0;
    constexpr quint8 LONG_NEAR = 1;
    constexpr quint8 LONG_FAR_REPEAT = 2;
    constexpr quint8 FIRST_SHORT = 24;
    constexpr quint8 KEEPS_DISTANCE = 0x80;
    constexpr size_t MIN_LONG_LITERALS = 64;
    constexpr size_t MIN_LONG_NEAR = 91;
    constexpr size_t MIN_LONG_FAR = 29;
    constexpr size_t MIN_FAR = 5;
    std::span<const quint8> literals = literalBytes;
    std::span<const quint32> nears = nearDistances;
    const std::span<const quint8> allCommands = commandBytes;
    size_t distance = 8;
    for(size_t half = 0; half < farDistances.size() && out.GetPosition() < size; half++)
    {
        const size_t halfStart = half * HALF_SIZE;
        const size_t halfEnd = std::min(size, halfStart + HALF_SIZE);
        std::span<const quint32> fars = farDistances[half];
        for(const quint8 command : half == 0 ? allCommands.first(firstCount) : allCommands.subspan(firstCount))
        {
            if(command >= FIRST_SHORT)
            {
                WriteLiterals(out, literals, command & 7, distance, mode);
                if((command & KEEPS_DISTANCE) == 0)
                {
                    distance = TakeNext(nears);
                }
                out.Repeat(distance, command >> 3 & 0xF);
            }
            else if(command == LONG_LITERALS)
            {
                WriteLiterals(out, literals, readLength() + MIN_LONG_LITERALS, distance, mode);
            }
            else if(command == LONG_NEAR)
            {
                distance = TakeNext(nears);
                out.Repeat(distance, readLength() + MIN_LONG_NEAR);
            }
            else
            {
                const size_t repeatSize = command == LONG_FAR_REPEAT ? readLength() + MIN_LONG_FAR : command + MIN_FAR;
                distance = TakeNext(fars) + out.GetPosition() - halfStart;
                out.Repeat(distance, repeatSize);
            }
        }
        if(out.GetPosition() > halfEnd || !fars.empty())
        {
            ThrowDamaged();
        }
        WriteLiterals(out, literals, halfEnd - out.GetPosition(), distance, mode);
    }
    if(!input.GetRest().empty())
    {
        ThrowDamaged();
    }
}

void NOodleChunk::UnpackLeviathan(NOodleInput input, NOodleOutput& out, unsigned mode)
{
    // How literals are stored, besides IS_ADDED and IS_RAW
    constexpr unsigned HAS_FIRST = 2; // The first one of each group has its own array.
    constexpr unsigned BY_POSITION_4 = 3;
    constexpr unsigned BY_LAST = 4; // The byte before says which array is next.
    constexpr unsigned BY_POSITION_16 = 5;
    constexpr std::array<size_t, 6> LITERAL_ARRAYS = { 1, 1, 2, 4, 16, 16 };
    constexpr size_t COMMAND_ARRAYS = 8;
    constexpr quint8 HAS_COMMAND_ARRAYS = 0x83;
    constexpr size_t DISTANCE_LIMIT = 3; // at most one distance for this many bytes
    constexpr size_t LENGTH_LIMIT = 5;
    constexpr size_t LONG_LITERALS = 3;
    constexpr size_t LONG_REPEAT = 7;
    constexpr size_t MIN_REPEAT = 2;
    constexpr size_t MIN_LONG_REPEAT = 6;
    if(mode >= LITERAL_ARRAYS.size())
    {
        ThrowDamaged();
    }
    const size_t size = out.GetLeft();
    CopyFirst(input, out);
    NOodleRepeats repeats;
    repeats.ReadDistances(input, size / DISTANCE_LIMIT);
    repeats.ReadLengths(input, size / LENGTH_LIMIT);
    std::vector<NOodleArray::NBytes> literalArrays;
    if(mode <= IS_RAW)
    {
        literalArrays.push_back(NOodleArray::Read(input, size));
    }
    else
    {
        literalArrays = NOodleArray::ReadSeveral(input, LITERAL_ARRAYS[mode], size);
    }
    std::vector<NOodleArray::NBytes> commandArrays;
    if(input.Peek() == HAS_COMMAND_ARRAYS)
    {
        static_cast<void>(input.ReadU8());
        commandArrays = NOodleArray::ReadSeveral(input, COMMAND_ARRAYS, size);
    }
    else
    {
        commandArrays.push_back(NOodleArray::Read(input, size));
    }
    repeats.ReadBits(input.GetRest());

    std::vector<std::span<const quint8>> literals(literalArrays.begin(), literalArrays.end());
    std::vector<std::span<const quint8>> commands(commandArrays.begin(), commandArrays.end());
    size_t commandCount = 0;
    for(const std::span<const quint8> array : commands)
    {
        commandCount += array.size();
    }
    std::span<const quint32> distances = repeats.GetDistances();
    std::span<const quint32> lengths = repeats.GetLengths();
    NOodleRecent<7> recent;
    const auto writeLiterals = [&literals, &out, &recent, mode](size_t count)
    {
        const size_t distance = recent.GetLast();
        switch(mode)
        {
        case HAS_FIRST:
            if(count > 0)
            {
                out.Add(TakeNext(literals[1]), distance);
                out.Add(literals[0], count - 1, distance);
            }
            break;
        case BY_POSITION_4:
        case BY_POSITION_16:
            for(; count > 0; count--)
            {
                out.Add(TakeNext(literals[out.GetPosition() % literals.size()]), distance);
            }
            break;
        case BY_LAST:
            for(; count > 0; count--)
            {
                out.Write(TakeNext(literals[out.GetLast() >> 4]));
            }
            break;
        default:
            WriteLiterals(out, literals[0], count, distance, mode);
        }
    };
    for(size_t index = 0; index < commandCount; index++)
    {
        const quint8 command = TakeNext(commands[out.GetPosition() % commands.size()]);
        size_t literalCount = command >> 3 & 3;
        if(literalCount == LONG_LITERALS)
        {
            literalCount = TakeNext(lengths);
        }
        writeLiterals(literalCount);
        recent.Use(command >> 5, distances);
        size_t repeatSize = (command & 7) + MIN_REPEAT;
        if((command & 7) == LONG_REPEAT)
        {
            if(lengths.empty())
            {
                ThrowDamaged();
            }
            repeatSize = lengths.back() + MIN_LONG_REPEAT; // These are at the end, in the opposite order.
            lengths = lengths.first(lengths.size() - 1);
        }
        out.Repeat(recent.GetLast(), repeatSize);
    }
    if(!distances.empty() || !lengths.empty())
    {
        ThrowDamaged();
    }
    writeLiterals(out.GetLeft());
}

}
