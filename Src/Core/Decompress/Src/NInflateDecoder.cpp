#include "NInflateDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HISTORY_SIZE = 32 * 1024;
constexpr size_t HISTORY_SIZE_64 = 64 * 1024;
constexpr size_t MAX_MATCH = 258;
constexpr size_t MAX_MATCH_64 = 65538;
constexpr size_t MAX_LITERALS_BEFORE_MATCH = 2; // that DecodeSymbols writes in the same step

constexpr unsigned MAX_CODE_BITS = 15;
constexpr unsigned LITERAL_TABLE_BITS = 11;
constexpr unsigned DISTANCE_TABLE_BITS = 8;
constexpr unsigned PRE_TABLE_BITS = 7;

// A table entry says what to do next, so the decoder does not look at the symbol itself:
//   bits 0-4   bits of the code to drop
//   bits 5-9   number of extra bits, or the index size of the second table
//   bits 10-13 one NEntryType flag, 0 for a match length or distance
//   bits 16-31 literal, base value, or the start of the second table
enum NEntryType : quint32
{
    TYPE_LITERAL = 1U << 10,
    TYPE_END = 1U << 11,
    TYPE_SUBTABLE = 1U << 12,
    TYPE_INVALID = 1U << 13
};
constexpr quint32 CODE_BITS_MASK = 0x1F;
constexpr unsigned EXTRA_SHIFT = 5;
constexpr quint32 EXTRA_MASK = 0x1F;
constexpr unsigned VALUE_SHIFT = 16;

constexpr quint32 END_OF_BLOCK = 256;
constexpr size_t FIRST_LENGTH_SYMBOL = 257;
constexpr size_t LENGTH_SYMBOLS = 29;
constexpr size_t PRE_SYMBOLS = 19;

constexpr quint32 MakeEntry(quint32 value, quint32 extraBits, quint32 type = 0)
{
    return (value << VALUE_SHIFT) | (extraBits << EXTRA_SHIFT) | type;
}

constexpr std::array<quint8, LENGTH_SYMBOLS> LENGTH_EXTRA{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
constexpr std::array<quint8, PRE_SYMBOLS> PRE_ORDER{ 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

constexpr size_t MAX_LITERALS = 288;
constexpr size_t MAX_DISTANCES = 32;

// Entries without the code length, which the table builder adds
constexpr std::array<quint32, MAX_LITERALS> MakeLiteralValues(bool is64)
{
    std::array<quint32, MAX_LITERALS> values{};
    for(quint32 literal = 0; literal < END_OF_BLOCK; literal++)
    {
        values[literal] = MakeEntry(literal, 0, TYPE_LITERAL);
    }
    values[END_OF_BLOCK] = MakeEntry(0, 0, TYPE_END);
    quint32 base = 3;
    for(size_t index = 0; index < LENGTH_SYMBOLS; index++)
    {
        values[FIRST_LENGTH_SYMBOL + index] = MakeEntry(base, LENGTH_EXTRA[index]);
        base += 1U << LENGTH_EXTRA[index];
    }
    // The last length symbol does not follow the pattern.
    values[FIRST_LENGTH_SYMBOL + LENGTH_SYMBOLS - 1] = is64 ? MakeEntry(3, 16) : MakeEntry(MAX_MATCH, 0);
    values[MAX_LITERALS - 2] = TYPE_INVALID;
    values[MAX_LITERALS - 1] = TYPE_INVALID;
    return values;
}

constexpr std::array<quint32, MAX_DISTANCES> MakeDistanceValues(bool is64)
{
    std::array<quint32, MAX_DISTANCES> values{};
    quint32 base = 1;
    for(quint32 symbol = 0; symbol < MAX_DISTANCES; symbol++)
    {
        const quint32 extraBits = symbol < 4 ? 0 : symbol / 2 - 1;
        const bool isValid = symbol < 30 || is64;
        values[symbol] = isValid ? MakeEntry(base, extraBits) : static_cast<quint32>(TYPE_INVALID);
        base += 1U << extraBits;
    }
    return values;
}

constexpr std::array<quint32, PRE_SYMBOLS> MakePreValues()
{
    std::array<quint32, PRE_SYMBOLS> values{};
    for(quint32 symbol = 0; symbol < PRE_SYMBOLS; symbol++)
    {
        values[symbol] = MakeEntry(symbol, 0);
    }
    return values;
}

constexpr auto LITERAL_VALUES = MakeLiteralValues(false);
constexpr auto LITERAL_VALUES_64 = MakeLiteralValues(true);
constexpr auto DISTANCE_VALUES = MakeDistanceValues(false);
constexpr auto DISTANCE_VALUES_64 = MakeDistanceValues(true);
constexpr auto PRE_VALUES = MakePreValues();

quint32 ReverseBits(quint32 code, unsigned size)
{
    quint32 reversed = 0;
    for(unsigned bit = 0; bit < size; bit++)
    {
        reversed = (reversed << 1) | ((code >> bit) & 1);
    }
    return reversed;
}

// Codes longer than tableBits continue in a second table that starts after the first one.
void BuildTable(std::span<quint32> table, unsigned tableBits, std::span<const quint8> lengths, const quint32* values)
{
    std::array<quint32, MAX_CODE_BITS + 1> counts{};
    for(const quint8 length : lengths)
    {
        counts[length]++;
    }
    counts[0] = 0;

    std::array<quint32, MAX_CODE_BITS + 1> nextCodes{};
    quint32 code = 0;
    quint32 usedCodes = 0;
    qint32 left = 1;
    for(unsigned length = 1; length <= MAX_CODE_BITS; length++)
    {
        code = (code + counts[length - 1]) << 1;
        nextCodes[length] = code;
        left = left * 2 - static_cast<qint32>(counts[length]);
        usedCodes += counts[length];
        if(left < 0)
        {
            ThrowDamaged();
        }
    }
    // Only a code with a single symbol may be incomplete.
    if(left > 0 && usedCodes > 1)
    {
        ThrowDamaged();
    }

    const size_t tableSize = size_t{ 1 } << tableBits;
    std::fill_n(table.begin(), tableSize, static_cast<quint32>(TYPE_INVALID));

    size_t nextFree = tableSize;
    for(unsigned length = 1; length <= MAX_CODE_BITS; length++)
    {
        for(size_t symbol = 0; counts[length] > 0 && symbol < lengths.size(); symbol++)
        {
            if(lengths[symbol] != length)
            {
                continue;
            }
            const quint32 reversed = ReverseBits(nextCodes[length]++, length);
            if(length <= tableBits)
            {
                for(size_t slot = reversed; slot < tableSize; slot += size_t{ 1 } << length)
                {
                    table[slot] = values[symbol] | length;
                }
                counts[length]--;
                continue;
            }

            const size_t prefix = reversed & (tableSize - 1);
            if(!(table[prefix] & TYPE_SUBTABLE))
            {
                // Codes come in order of length, so make the second table just large enough for the codes with this prefix.
                unsigned subBits = length - tableBits;
                qint32 room = (1 << subBits) - static_cast<qint32>(counts[length]);
                while(room > 0 && subBits + tableBits < MAX_CODE_BITS)
                {
                    subBits++;
                    room = room * 2 - static_cast<qint32>(counts[subBits + tableBits]);
                }
                if(nextFree + (size_t{ 1 } << subBits) > table.size())
                {
                    ThrowDamaged();
                }
                std::fill_n(table.begin() + static_cast<ptrdiff_t>(nextFree), size_t{ 1 } << subBits, static_cast<quint32>(TYPE_INVALID));
                table[prefix] = MakeEntry(static_cast<quint32>(nextFree), subBits, TYPE_SUBTABLE) | tableBits;
                nextFree += size_t{ 1 } << subBits;
            }
            const size_t start = table[prefix] >> VALUE_SHIFT;
            const size_t subSize = size_t{ 1 } << ((table[prefix] >> EXTRA_SHIFT) & EXTRA_MASK);
            for(size_t slot = reversed >> tableBits; slot < subSize; slot += size_t{ 1 } << (length - tableBits))
            {
                table[start + slot] = values[symbol] | (length - tableBits);
            }
            counts[length]--;
        }
    }
}

}

NInflateDecoder::NInflateDecoder(NInputPtr input, NInflateKind kind)
    : NWindowDecoder(kind == NInflateKind::DEFLATE64 ? HISTORY_SIZE_64 : HISTORY_SIZE, (kind == NInflateKind::DEFLATE64 ? MAX_MATCH_64 : MAX_MATCH) + MAX_LITERALS_BEFORE_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , kind(kind)
    , isDeflate64(kind == NInflateKind::DEFLATE64)
{
}

void NInflateDecoder::Restart()
{
    this->isFinished = false;
    this->isLastBlock = false;
    this->blockState = NBlockState::HEADER;
}

void NInflateDecoder::Decode()
{
    while(this->writePos < this->writeLimit && !this->isFinished)
    {
        switch(this->blockState)
        {
        case NBlockState::HEADER:
            if(this->isLastBlock)
            {
                this->bits.AlignToByte();
                this->isFinished = true;
            }
            else
            {
                ReadBlockHeader();
            }
            break;
        case NBlockState::STORED:
            CopyStored();
            break;
        case NBlockState::CODED:
            DecodeSymbols();
            break;
        }
    }
}

void NInflateDecoder::ReadBlockHeader()
{
    this->bits.Fill();
    this->isLastBlock = this->bits.Take(1) != 0;
    const quint32 blockType = this->bits.Take(2);
    switch(blockType)
    {
    case 0:
    {
        this->bits.AlignToByte();
        const quint16 size = this->input->ReadLe16();
        if(this->kind != NInflateKind::NSIS && (size ^ this->input->ReadLe16()) != 0xFFFF)
        {
            ThrowDamaged();
        }
        this->storedSize = size;
        this->blockState = NBlockState::STORED;
        break;
    }
    case 1:
        UseFixedCodes();
        this->blockState = NBlockState::CODED;
        break;
    case 2:
        ReadDynamicCodes();
        this->blockState = NBlockState::CODED;
        break;
    default:
        ThrowDamaged();
    }
}

void NInflateDecoder::UseFixedCodes()
{
    std::array<quint8, MAX_LITERAL_SYMBOLS> lengths;
    std::fill(lengths.begin(), lengths.begin() + 144, quint8{ 8 });
    std::fill(lengths.begin() + 144, lengths.begin() + 256, quint8{ 9 });
    std::fill(lengths.begin() + 256, lengths.begin() + 280, quint8{ 7 });
    std::fill(lengths.begin() + 280, lengths.end(), quint8{ 8 });
    BuildTable(this->literalTable, LITERAL_TABLE_BITS, lengths, this->isDeflate64 ? LITERAL_VALUES_64.data() : LITERAL_VALUES.data());

    std::array<quint8, MAX_DISTANCE_SYMBOLS> distanceLengths;
    distanceLengths.fill(5);
    BuildTable(this->distanceTable, DISTANCE_TABLE_BITS, distanceLengths, this->isDeflate64 ? DISTANCE_VALUES_64.data() : DISTANCE_VALUES.data());
}

void NInflateDecoder::ReadDynamicCodes()
{
    this->bits.Fill();
    const size_t literalCount = this->bits.Take(5) + 257;
    const size_t distanceCount = this->bits.Take(5) + 1;
    const size_t preCount = this->bits.Take(4) + 4;
    if(literalCount > MAX_LITERAL_SYMBOLS)
    {
        ThrowDamaged();
    }

    std::array<quint8, PRE_SYMBOLS> preLengths{};
    for(size_t index = 0; index < preCount; index++)
    {
        preLengths[PRE_ORDER[index]] = static_cast<quint8>(this->bits.Read(3));
    }
    std::array<quint32, size_t{ 1 } << PRE_TABLE_BITS> preTable;
    BuildTable(preTable, PRE_TABLE_BITS, preLengths, PRE_VALUES.data());

    std::array<quint8, MAX_LITERAL_SYMBOLS + MAX_DISTANCE_SYMBOLS> lengths{};
    size_t index = 0;
    while(index < literalCount + distanceCount)
    {
        this->bits.Fill();
        const quint32 entry = preTable[this->bits.Peek(PRE_TABLE_BITS)];
        if(entry & TYPE_INVALID)
        {
            ThrowDamaged();
        }
        this->bits.Drop(entry & CODE_BITS_MASK);
        const quint32 symbol = entry >> VALUE_SHIFT;
        if(symbol < 16)
        {
            lengths[index++] = static_cast<quint8>(symbol);
            continue;
        }

        quint8 value = 0;
        size_t repeat = 0;
        if(symbol == 16)
        {
            if(index == 0)
            {
                ThrowDamaged();
            }
            value = lengths[index - 1];
            repeat = 3 + this->bits.Take(2);
        }
        else
        {
            repeat = symbol == 17 ? 3 + this->bits.Take(3) : 11 + this->bits.Take(7);
        }
        if(index + repeat > literalCount + distanceCount)
        {
            ThrowDamaged();
        }
        std::fill_n(lengths.begin() + static_cast<ptrdiff_t>(index), repeat, value);
        index += repeat;
    }
    if(lengths[END_OF_BLOCK] == 0)
    {
        ThrowDamaged();
    }

    const std::span<const quint8> allLengths(lengths);
    BuildTable(this->literalTable, LITERAL_TABLE_BITS, allLengths.first(literalCount), this->isDeflate64 ? LITERAL_VALUES_64.data() : LITERAL_VALUES.data());
    BuildTable(this->distanceTable, DISTANCE_TABLE_BITS, allLengths.subspan(literalCount, distanceCount), this->isDeflate64 ? DISTANCE_VALUES_64.data() : DISTANCE_VALUES.data());
}

void NInflateDecoder::CopyStored()
{
    if(this->storedSize > 0)
    {
        const size_t size = std::min(this->storedSize, this->writeLimit - this->writePos);
        const size_t count = this->input->ReadSome(this->window + this->writePos, size);
        if(count == 0)
        {
            ThrowDamaged();
        }
        this->writePos += count;
        this->storedSize -= count;
    }
    if(this->storedSize == 0)
    {
        this->blockState = NBlockState::HEADER;
    }
}

void NInflateDecoder::DecodeSymbols()
{
    // Work on copies, so the compiler can keep them in registers.
    NLsbBitReader reader = this->bits;
    quint8* const start = this->window;
    quint8* out = start + this->writePos;
    quint8* const limit = start + this->writeLimit;
    while(out < limit)
    {
        reader.Fill();
        quint32 entry = this->literalTable[reader.Peek(LITERAL_TABLE_BITS)];
        // Two literals and the code of the next symbol fit in the bits of one Fill.
        if(entry & TYPE_LITERAL)
        {
            reader.Drop(entry & CODE_BITS_MASK);
            *out++ = static_cast<quint8>(entry >> VALUE_SHIFT);
            entry = this->literalTable[reader.Peek(LITERAL_TABLE_BITS)];
            if(entry & TYPE_LITERAL)
            {
                reader.Drop(entry & CODE_BITS_MASK);
                *out++ = static_cast<quint8>(entry >> VALUE_SHIFT);
                entry = this->literalTable[reader.Peek(LITERAL_TABLE_BITS)];
            }
        }
        reader.Drop(entry & CODE_BITS_MASK);
        if(entry & TYPE_SUBTABLE)
        {
            entry = this->literalTable[(entry >> VALUE_SHIFT) + reader.Peek((entry >> EXTRA_SHIFT) & EXTRA_MASK)];
            reader.Drop(entry & CODE_BITS_MASK);
        }
        if(entry & (TYPE_LITERAL | TYPE_END | TYPE_INVALID))
        {
            if(entry & TYPE_LITERAL)
            {
                *out++ = static_cast<quint8>(entry >> VALUE_SHIFT);
                continue;
            }
            if(entry & TYPE_INVALID)
            {
                ThrowDamaged();
            }
            this->blockState = NBlockState::HEADER;
            break;
        }

        reader.Fill();
        const size_t length = (entry >> VALUE_SHIFT) + reader.Take((entry >> EXTRA_SHIFT) & EXTRA_MASK);
        entry = this->distanceTable[reader.Peek(DISTANCE_TABLE_BITS)];
        reader.Drop(entry & CODE_BITS_MASK);
        if(entry & TYPE_SUBTABLE)
        {
            entry = this->distanceTable[(entry >> VALUE_SHIFT) + reader.Peek((entry >> EXTRA_SHIFT) & EXTRA_MASK)];
            reader.Drop(entry & CODE_BITS_MASK);
        }
        if(entry & TYPE_INVALID)
        {
            ThrowDamaged();
        }
        const size_t distance = (entry >> VALUE_SHIFT) + reader.Take((entry >> EXTRA_SHIFT) & EXTRA_MASK);
        if(distance > static_cast<size_t>(out - start))
        {
            ThrowDamaged();
        }
        CopyMatchTo(out, distance, length);
        out += length;
    }
    this->bits = reader;
    this->writePos = static_cast<size_t>(out - start);
}

}
