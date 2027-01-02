#include "NLzfseBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NReverseBits.h"

// Ported from the LZFSE reference implementation of Apple (BSD license, see Licenses/THIRD_PARTY_NOTICES.txt).

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_END = 0x24787662;    // "bvx$"
constexpr quint32 MAGIC_STORED = 0x2D787662; // "bvx-"
constexpr quint32 MAGIC_V1 = 0x31787662;     // "bvx1"
constexpr quint32 MAGIC_V2 = 0x32787662;     // "bvx2"
constexpr quint32 MAGIC_LZVN = 0x6E787662;   // "bvxn"

constexpr size_t LENGTH_SYMBOLS = 20;
constexpr size_t DISTANCE_SYMBOLS = 64;
constexpr size_t LITERAL_SYMBOLS = 256;
constexpr size_t LENGTH_STATES = 64;
constexpr size_t DISTANCE_STATES = 256;
constexpr size_t LITERAL_STATES = 1024;
constexpr size_t MAX_LITERALS = 40000; // in one block
constexpr size_t LITERAL_STREAMS = 4;

constexpr std::array<quint8, LENGTH_SYMBOLS> LITERAL_COUNT_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 5, 8 };
constexpr std::array<quint8, LENGTH_SYMBOLS> MATCH_LENGTH_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 5, 8, 11 };
constexpr std::array<quint8, DISTANCE_SYMBOLS> DISTANCE_BITS = []
{
    std::array<quint8, DISTANCE_SYMBOLS> bits{};
    for(size_t index = 0; index < bits.size(); index++)
    {
        bits[index] = static_cast<quint8>(index / 4);
    }
    return bits;
}();

struct NHeader
{
    quint32 literalCount = 0;
    quint32 matchCount = 0;
    quint32 literalBytes = 0;
    quint32 matchBytes = 0;
    unsigned literalUnused = 0; // bits at the end of the packed literals
    unsigned matchUnused = 0;
    std::array<quint32, LITERAL_STREAMS> literalStates{};
    quint32 literalCountState = 0;
    quint32 lengthState = 0;
    quint32 distanceState = 0;
    std::array<quint16, LENGTH_SYMBOLS + LENGTH_SYMBOLS + DISTANCE_SYMBOLS + LITERAL_SYMBOLS> frequencies{};
    size_t size = 0;
};

struct NLiteralEntry
{
    qint16 delta = 0;
    quint8 bits = 0;
    quint8 symbol = 0;
};

struct NValueEntry
{
    qint32 base = 0;
    qint16 delta = 0;
    quint8 totalBits = 0;
    quint8 valueBits = 0;
};

quint32 ReadLe32(std::span<const quint8> data, size_t pos)
{
    if(pos + sizeof(quint32) > data.size())
    {
        ThrowDamaged();
    }
    const quint32 value = qFromLittleEndian<quint32>(data.data() + pos);
    return value;
}

quint64 ReadLe64(std::span<const quint8> data, size_t pos)
{
    const quint64 value = ReadLe32(data, pos) | (quint64{ ReadLe32(data, pos + sizeof(quint32)) } << 32);
    return value;
}

// Calls add(symbol, delta, bits) for each state of the coder, in order.
template <typename NAdd>
void VisitStates(std::span<const quint16> frequencies, size_t stateCount, const NAdd& add)
{
    size_t sum = 0;
    for(size_t symbol = 0; symbol < frequencies.size(); symbol++)
    {
        const quint32 frequency = frequencies[symbol];
        sum += frequency;
        if(sum > stateCount)
        {
            ThrowDamaged();
        }
        if(frequency == 0)
        {
            continue;
        }
        const int bits = std::countl_zero(frequency) - std::countl_zero(static_cast<quint32>(stateCount));
        const int split = static_cast<int>((2 * stateCount) >> bits) - static_cast<int>(frequency);
        for(int index = 0; index < static_cast<int>(frequency); index++)
        {
            const bool isLow = index < split;
            const int stateBits = isLow ? bits : bits - 1;
            const int delta = isLow ? ((static_cast<int>(frequency) + index) << bits) - static_cast<int>(stateCount) : (index - split) << stateBits;
            add(symbol, static_cast<qint16>(delta), static_cast<quint8>(stateBits));
        }
    }
    // The other states are never used in good data.
}

template <size_t STATES>
std::array<NValueEntry, STATES> MakeValues(std::span<const quint16> frequencies, std::span<const quint8> extraBits)
{
    std::vector<qint32> bases;
    qint32 base = 0;
    for(const quint8 bits : extraBits)
    {
        bases.push_back(base);
        base += 1 << bits;
    }
    std::array<NValueEntry, STATES> table{};
    size_t count = 0;
    VisitStates(frequencies, STATES, [&](size_t symbol, qint16 delta, quint8 bits)
                {
                    table[count++] = { bases[symbol], delta, static_cast<quint8>(bits + extraBits[symbol]), extraBits[symbol] };
                });
    return table;
}

template <size_t STATES>
[[gnu::always_inline]] inline quint32 DecodeValue(const std::array<NValueEntry, STATES>& table, quint32& state, NReverseBits& bits)
{
    const NValueEntry& entry = table[state & (STATES - 1)];
    const quint32 value = static_cast<quint32>(bits.Take(entry.totalBits));
    state = static_cast<quint32>(entry.delta + static_cast<qint32>(value >> entry.valueBits));
    return static_cast<quint32>(entry.base) + (value & ((1U << entry.valueBits) - 1));
}

// The frequencies are stored with a fixed code of 2 to 14 bits.
void ReadFrequencies(std::span<const quint8> packed, NHeader& header)
{
    constexpr std::array<quint8, 32> BITS{ 2, 3, 2, 5, 2, 3, 2, 8, 2, 3, 2, 5, 2, 3, 2, 14, 2, 3, 2, 5, 2, 3, 2, 8, 2, 3, 2, 5, 2, 3, 2, 14 };
    constexpr std::array<quint8, 32> VALUES{ 0, 2, 1, 4, 0, 3, 1, 0, 0, 2, 1, 5, 0, 3, 1, 0, 0, 2, 1, 6, 0, 3, 1, 0, 0, 2, 1, 7, 0, 3, 1, 0 };
    constexpr quint8 MIDDLE_BITS = 8;
    constexpr quint8 LONG_BITS = 14;
    if(packed.empty())
    {
        return;
    }
    quint32 bits = 0;
    unsigned count = 0;
    size_t pos = 0;
    for(quint16& frequency : header.frequencies)
    {
        while(pos < packed.size() && count + 8 <= 32)
        {
            bits |= quint32{ packed[pos++] } << count;
            count += 8;
        }
        const quint32 code = bits & 31;
        const quint8 size = BITS[code];
        if(size > count)
        {
            ThrowDamaged();
        }
        frequency = size == MIDDLE_BITS ? static_cast<quint16>(8 + (bits >> 4 & 0xF)) : (size == LONG_BITS ? static_cast<quint16>(24 + (bits >> 4 & 0x3FF)) : VALUES[code]);
        bits >>= size;
        count -= size;
    }
}

NHeader ReadHeader(std::span<const quint8> packed)
{
    constexpr quint64 MASK_10 = 0x3FF;
    constexpr quint64 MASK_20 = 0xFFFFF;
    constexpr size_t PACKED_HEADER_SIZE = 32;
    constexpr quint32 MAX_UNUSED = 7;
    NHeader header;
    if(ReadLe32(packed, 0) == MAGIC_V2)
    {
        const quint64 first = ReadLe64(packed, 8);
        const quint64 second = ReadLe64(packed, 16);
        const quint64 third = ReadLe64(packed, 24);
        header.literalCount = first & MASK_20;
        header.literalBytes = first >> 20 & MASK_20;
        header.matchCount = first >> 40 & MASK_20;
        header.literalUnused = 7 - static_cast<unsigned>(first >> 60 & 7);
        for(size_t index = 0; index < LITERAL_STREAMS; index++)
        {
            header.literalStates[index] = second >> (10 * index) & MASK_10;
        }
        header.matchBytes = second >> 40 & MASK_20;
        header.matchUnused = 7 - static_cast<unsigned>(second >> 60 & 7);
        header.size = third & 0xFFFFFFFF;
        header.literalCountState = third >> 32 & MASK_10;
        header.lengthState = third >> 42 & MASK_10;
        header.distanceState = third >> 52 & MASK_10;
        if(header.size < PACKED_HEADER_SIZE || header.size > packed.size())
        {
            ThrowDamaged();
        }
        ReadFrequencies(packed.first(header.size).subspan(PACKED_HEADER_SIZE), header);
    }
    else
    {
        constexpr size_t FREQUENCY_POS = 50;
        const auto readLe16 = [packed](size_t pos)
        {
            const quint16 value = static_cast<quint16>(ReadLe32(packed, pos) & 0xFFFF);
            return value;
        };
        header.literalCount = ReadLe32(packed, 12);
        header.matchCount = ReadLe32(packed, 16);
        header.literalBytes = ReadLe32(packed, 20);
        header.matchBytes = ReadLe32(packed, 24);
        header.literalUnused = 0U - ReadLe32(packed, 28);
        for(size_t index = 0; index < LITERAL_STREAMS; index++)
        {
            header.literalStates[index] = readLe16(32 + index * 2);
        }
        header.matchUnused = 0U - ReadLe32(packed, 40);
        header.literalCountState = readLe16(44);
        header.lengthState = readLe16(46);
        header.distanceState = readLe16(48);
        for(size_t index = 0; index < header.frequencies.size(); index++)
        {
            header.frequencies[index] = readLe16(FREQUENCY_POS + index * 2);
        }
        header.size = FREQUENCY_POS + header.frequencies.size() * 2 + 2; // with 2 unused bytes at the end
    }
    if(header.literalCount > MAX_LITERALS || header.literalCount % LITERAL_STREAMS != 0 || header.literalUnused > MAX_UNUSED || header.matchUnused > MAX_UNUSED ||
       header.size > packed.size() || header.literalBytes > packed.size() - header.size || header.matchBytes > packed.size() - header.size - header.literalBytes)
    {
        ThrowDamaged();
    }
    return header;
}

// Copies byte by byte, because the source and the target can overlap.
inline void CopyMatch(std::span<quint8> out, size_t& pos, size_t distance, size_t length)
{
    if(distance == 0 || distance > pos || length > out.size() - pos)
    {
        ThrowDamaged();
    }
    quint8* to = out.data() + pos;
    const quint8* from = to - distance;
    if(distance >= length)
    {
        std::memcpy(to, from, length);
    }
    else
    {
        for(size_t index = 0; index < length; index++)
        {
            to[index] = from[index];
        }
    }
    pos += length;
}

// Unpacks a block with entropy coding and returns its packed size.
size_t UnpackCoded(std::span<const quint8> packed, std::span<quint8> out, size_t& pos)
{
    const NHeader header = ReadHeader(packed);
    const std::span<const quint16> frequencies = header.frequencies;
    std::array<NLiteralEntry, LITERAL_STATES> literalTable{};
    size_t stateCount = 0;
    VisitStates(frequencies.last(LITERAL_SYMBOLS), LITERAL_STATES, [&](size_t symbol, qint16 delta, quint8 bits)
                {
                    literalTable[stateCount++] = { delta, bits, static_cast<quint8>(symbol) };
                });
    const std::array<NValueEntry, LENGTH_STATES> literalCounts = MakeValues<LENGTH_STATES>(frequencies.first(LENGTH_SYMBOLS), LITERAL_COUNT_BITS);
    const std::array<NValueEntry, LENGTH_STATES> lengths = MakeValues<LENGTH_STATES>(frequencies.subspan(LENGTH_SYMBOLS, LENGTH_SYMBOLS), MATCH_LENGTH_BITS);
    const std::array<NValueEntry, DISTANCE_STATES> distances = MakeValues<DISTANCE_STATES>(frequencies.subspan(2 * LENGTH_SYMBOLS, DISTANCE_SYMBOLS), DISTANCE_BITS);

    // The header is before the data, so the bit reader has readable bytes there.
    const quint8* literalStart = packed.data() + header.size;
    const quint8* matchStart = literalStart + header.literalBytes;
    std::vector<quint8> literals(header.literalCount);
    NReverseBits literalBits(literalStart, matchStart, header.literalUnused);
    std::array<quint32, LITERAL_STREAMS> states = header.literalStates;
    for(size_t index = 0; index < literals.size(); index += LITERAL_STREAMS)
    {
        literalBits.Fill();
        for(size_t stream = 0; stream < LITERAL_STREAMS; stream++)
        {
            const NLiteralEntry& entry = literalTable[states[stream] & (LITERAL_STATES - 1)];
            literals[index + stream] = entry.symbol;
            states[stream] = static_cast<quint32>(entry.delta + static_cast<qint32>(literalBits.Take(entry.bits)));
        }
    }

    NReverseBits matchBits(matchStart, matchStart + header.matchBytes, header.matchUnused);
    quint32 literalCountState = header.literalCountState;
    quint32 lengthState = header.lengthState;
    quint32 distanceState = header.distanceState;
    size_t literalPos = 0;
    size_t distance = 0;
    for(quint32 index = 0; index < header.matchCount; index++)
    {
        matchBits.Fill();
        const size_t literalCount = DecodeValue(literalCounts, literalCountState, matchBits);
        const size_t length = DecodeValue(lengths, lengthState, matchBits);
        const size_t newDistance = DecodeValue(distances, distanceState, matchBits);
        distance = newDistance == 0 ? distance : newDistance;
        if(literalCount > literals.size() - literalPos || literalCount > out.size() - pos)
        {
            ThrowDamaged();
        }
        std::memcpy(out.data() + pos, literals.data() + literalPos, literalCount);
        literalPos += literalCount;
        pos += literalCount;
        if(length > 0)
        {
            CopyMatch(out, pos, distance, length);
        }
    }
    return header.size + header.literalBytes + header.matchBytes;
}

}

void NLzfseBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    size_t pos = 0;
    size_t used = UnpackBlock(packed, out, pos);
    while(used > 0)
    {
        packed = packed.subspan(used);
        used = UnpackBlock(packed, out, pos);
    }
    if(pos != out.size())
    {
        ThrowDamaged();
    }
}

size_t NLzfseBlock::UnpackBlock(std::span<const quint8> packed, std::span<quint8> out, size_t& pos)
{
    const quint32 magic = ReadLe32(packed, 0);
    if(magic == MAGIC_END)
    {
        return 0;
    }
    const size_t blockSize = ReadLe32(packed, 4);
    if(blockSize > out.size() - pos)
    {
        ThrowDamaged();
    }
    const size_t start = pos;
    size_t used = 0;
    if(magic == MAGIC_STORED)
    {
        constexpr size_t HEADER_SIZE = 8;
        used = HEADER_SIZE + blockSize;
        if(used > packed.size())
        {
            ThrowDamaged();
        }
        std::ranges::copy(packed.subspan(HEADER_SIZE, blockSize), out.begin() + static_cast<ptrdiff_t>(pos));
        pos += blockSize;
    }
    else if(magic == MAGIC_LZVN)
    {
        constexpr size_t HEADER_SIZE = 12;
        const size_t packedSize = ReadLe32(packed, 8);
        if(packedSize > packed.size() - HEADER_SIZE)
        {
            ThrowDamaged();
        }
        UnpackLzvn(packed.subspan(HEADER_SIZE, packedSize), out.first(pos + blockSize), pos);
        used = HEADER_SIZE + packedSize;
        pos += blockSize;
    }
    else if(magic == MAGIC_V1 || magic == MAGIC_V2)
    {
        used = UnpackCoded(packed, out.first(pos + blockSize), pos);
    }
    else
    {
        ThrowDamaged();
    }
    if(pos - start != blockSize)
    {
        ThrowDamaged();
    }
    return used;
}

void NLzfseBlock::UnpackLzvn(std::span<const quint8> packed, std::span<quint8> out, size_t start)
{
    constexpr quint8 OP_END = 0x06;
    constexpr quint8 OP_NOTHING = 0x0E;
    constexpr quint8 OP_NOTHING_TOO = 0x16;
    constexpr size_t LONG_BASE = 16;
    constexpr size_t MIN_MATCH = 3;
    size_t readPos = 0;
    size_t writePos = start;
    size_t distance = 0;
    const auto readByte = [&]
    {
        if(readPos == packed.size())
        {
            ThrowDamaged();
        }
        return packed[readPos++];
    };
    while(writePos < out.size())
    {
        const quint8 op = readByte();
        const quint8 high = op >> 4;
        size_t literalCount = 0;
        size_t length = 0;
        if(op == OP_END)
        {
            break;
        }
        if(op == OP_NOTHING || op == OP_NOTHING_TOO)
        {
            continue;
        }
        if(high == 0xE)
        {
            literalCount = op == 0xE0 ? readByte() + LONG_BASE : op & 0xF;
        }
        else if(high == 0xF)
        {
            length = op == 0xF0 ? readByte() + LONG_BASE : op & 0xF;
        }
        else if(high == 0xA || high == 0xB)
        {
            // 101LLMMM DDDDDDMM DDDDDDDD
            const quint32 low = readByte();
            const quint32 bits = low | (quint32{ readByte() } << 8);
            literalCount = op >> 3 & 3;
            length = ((op & 7U) << 2 | (bits & 3)) + MIN_MATCH;
            distance = bits >> 2;
        }
        else if(high == 0x7 || high == 0xD)
        {
            ThrowDamaged();
        }
        else
        {
            // LLMMMDDD: 7 means that the distance has 2 bytes, 6 that it is the last one again
            const quint8 kind = op & 7;
            literalCount = op >> 6;
            length = (op >> 3 & 7U) + MIN_MATCH;
            if(kind == 7)
            {
                distance = readByte();
                distance |= size_t{ readByte() } << 8;
            }
            else if(kind != 6)
            {
                distance = size_t{ kind } << 8 | readByte();
            }
            else if(op < 0x40)
            {
                ThrowDamaged();
            }
        }
        if(literalCount > packed.size() - readPos || literalCount > out.size() - writePos)
        {
            ThrowDamaged();
        }
        std::memcpy(out.data() + writePos, packed.data() + readPos, literalCount);
        readPos += literalCount;
        writePos += literalCount;
        if(length > 0)
        {
            CopyMatch(out, writePos, distance, length);
        }
    }
    if(writePos != out.size())
    {
        ThrowDamaged();
    }
}

}
