#include "NDistillDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WINDOW_SIZE = 8192;
constexpr size_t MAX_NODES = 0x274;
constexpr size_t END_SYMBOL = 0x100;
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = MAX_NODES;
constexpr unsigned MAX_OFFSET_BITS = 8;

struct NOffsetCode
{
    quint8 symbol = 0;
    quint8 length = 0;
};

constexpr quint32 Reverse(quint32 value, unsigned length)
{
    quint32 result = 0;
    for(unsigned bit = 0; bit < length; bit++)
    {
        result = (result << 1) | ((value >> bit) & 1);
    }
    return result;
}

// The codes for the upper six bits of a distance are fixed. The table is indexed by the next eight bits.
constexpr std::array<NOffsetCode, size_t{ 1 } << MAX_OFFSET_BITS> OFFSET_TABLE = []
{
    constexpr std::array<quint32, MAX_OFFSET_BITS + 1> COUNTS{ 0, 0, 0, 1, 3, 8, 12, 24, 16 };
    std::array<NOffsetCode, size_t{ 1 } << MAX_OFFSET_BITS> table{};
    quint32 firstCode = 0;
    quint8 symbol = 0;
    for(unsigned length = 1; length < COUNTS.size(); length++)
    {
        firstCode *= 2;
        for(quint32 bits = 0; bits < (1U << length); bits++)
        {
            const quint32 code = Reverse(bits, length);
            if(code >= firstCode && code < firstCode + COUNTS[length])
            {
                for(size_t index = bits; index < table.size(); index += size_t{ 1 } << length)
                {
                    table[index] = { symbol, static_cast<quint8>(length) };
                }
                symbol++;
            }
        }
        firstCode += COUNTS[length];
    }
    return table;
}();

}

NDistillDecoder::NDistillDecoder(NInputPtr input)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
{
}

void NDistillDecoder::ReadTree()
{
    constexpr unsigned MAX_NODE_BITS = 16;
    const size_t count = this->input->ReadLe16();
    const unsigned nodeBits = this->input->ReadU8();
    if(count < 2 || count > MAX_NODES || nodeBits == 0 || nodeBits > MAX_NODE_BITS)
    {
        ThrowDamaged();
    }
    this->nodes.resize(count);
    for(quint16& node : this->nodes)
    {
        node = static_cast<quint16>(this->bits.Read(nodeBits));
    }
}

size_t NDistillDecoder::ReadSymbol()
{
    // The root is the last pair. Numbers past the end are symbols.
    size_t node = this->nodes.size() - 2;
    size_t depth = 0;
    while(node < this->nodes.size())
    {
        if(node + 1 == this->nodes.size() || depth > MAX_NODES)
        {
            ThrowDamaged();
        }
        node = this->nodes[node + this->bits.Read(1)];
        depth++;
    }
    return node - this->nodes.size();
}

size_t NDistillDecoder::ReadDistance()
{
    // At the start of the file, distances need fewer bits.
    constexpr quint64 FIRST_LIMIT = 4;
    constexpr quint64 SYMBOL_COUNT = 64;
    constexpr unsigned MAX_EXTRA_BITS = 7;
    unsigned extraBits = 0;
    while(extraBits < MAX_EXTRA_BITS && this->position + SYMBOL_COUNT - FIRST_LIMIT >= SYMBOL_COUNT << extraBits)
    {
        extraBits++;
    }
    this->bits.Fill();
    const NOffsetCode code = OFFSET_TABLE[this->bits.Peek(MAX_OFFSET_BITS)];
    this->bits.Drop(code.length);
    return (size_t{ code.symbol } << extraBits) + this->bits.Take(extraBits) + 1;
}

void NDistillDecoder::Decode()
{
    this->bits.CheckEnd();
    if(this->nodes.empty())
    {
        ReadTree();
    }
    while(this->writePos < this->writeLimit)
    {
        const size_t symbol = ReadSymbol();
        if(symbol < END_SYMBOL)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            this->position++;
            continue;
        }
        if(symbol == END_SYMBOL)
        {
            this->isFinished = true;
            break;
        }
        const size_t length = symbol - END_SYMBOL - 1 + MIN_MATCH;
        if(length > MAX_MATCH)
        {
            ThrowDamaged();
        }
        const size_t distance = ReadDistance();
        for(size_t index = 0; index < length; index++)
        {
            // The window starts out full of spaces.
            this->window[this->writePos] = distance > this->writePos ? ' ' : this->window[this->writePos - distance];
            this->writePos++;
        }
        this->position += length;
    }
}

}
