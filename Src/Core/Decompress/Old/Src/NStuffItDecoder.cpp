#include "NStuffItDecoder.h"

#include "NStuffItTables.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 WINDOW_SIZE = 65536;
constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 MIN_MATCH = 3;
constexpr quint32 MEDIUM_MATCH = 318; // The length follows in 10 bits, or in 15 bits for the next symbol.
constexpr quint32 LONG_MATCH = 319;
constexpr quint32 END = 320;
constexpr quint32 LONG_BASE = 65;
constexpr unsigned MEDIUM_BITS = 10;
constexpr unsigned LONG_BITS = 15;
constexpr size_t MAX_MATCH = LONG_BASE + (1U << LONG_BITS) - 1;

quint32 ReverseBits(quint32 value, const unsigned size)
{
    quint32 result = 0;
    for(unsigned index = 0; index < size; index++)
    {
        result = result << 1 | (value & 1);
        value >>= 1;
    }
    return result;
}

// Turns the bits of each byte around.
class NTurnedSource final : public NByteSource
{
public:
    explicit NTurnedSource(NSourcePtr source)
        : source(std::move(source))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, const size_t size) override
    {
        static constexpr std::array<quint8, 256> TURNED = []
        {
            std::array<quint8, 256> table{};
            for(unsigned value = 0; value < table.size(); value++)
            {
                for(unsigned bit = 0; bit < 8; bit++)
                {
                    table[value] = static_cast<quint8>(table[value] | (value >> bit & 1) << (7 - bit));
                }
            }
            return table;
        }();
        const size_t count = this->source->Read(out, size);
        for(quint8& byte : std::span(out, count))
        {
            byte = TURNED[byte];
        }
        return count;
    }

private:
    NSourcePtr source;
};

}

NStuffItDecoder::NStuffItDecoder(NSourcePtr packed, const quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(MakeInput(std::make_unique<NTurnedSource>(std::move(packed))))
    , bits(*this->input)
    , leftSize(size)
{
}

quint32 NStuffItDecoder::ReadNumber(const unsigned size)
{
    const quint32 number = ReverseBits(this->bits.Read(size), size);
    return number;
}

void NStuffItDecoder::ReadHeader()
{
    constexpr unsigned SET_SHIFT = 4;
    constexpr quint32 IS_SAME = 8; // both codes for bytes and lengths
    constexpr quint32 OFFSET_MASK = 7;
    constexpr size_t MIN_OFFSETS = 10;
    const quint32 head = ReadNumber(8);
    const size_t set = head >> SET_SHIFT;
    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint8, MAX_OFFSET_SYMBOLS> offsets{};
    if(set == 0)
    {
        ReadLengths(lengths);
        this->symbolTables[0].Build(lengths.data(), lengths.size());
        if((head & IS_SAME) == 0)
        {
            ReadLengths(lengths);
        }
        this->symbolTables[1].Build(lengths.data(), lengths.size());
        ReadLengths(std::span(offsets).first(MIN_OFFSETS + (head & OFFSET_MASK)));
    }
    else
    {
        const NStuffItTables::NCodeSet codes = NStuffItTables::GetCodeSet(set);
        this->symbolTables[0].Build(codes.afterBytes.data(), codes.afterBytes.size());
        this->symbolTables[1].Build(codes.afterMatches.data(), codes.afterMatches.size());
        std::ranges::copy(codes.offsets, offsets.begin());
    }
    this->offsetTable.Build(offsets.data(), offsets.size());
}

void NStuffItDecoder::ReadLengths(const std::span<quint8> lengths)
{
    constexpr quint32 NO_CODE = 31; // up to here, the symbol is the length
    constexpr quint32 LONGER = 32;
    constexpr quint32 SHORTER = 33;
    constexpr quint32 REPEAT_ONE = 34;
    constexpr quint32 REPEAT_SHORT = 35;
    constexpr quint32 REPEAT_LONG = 36;
    constexpr unsigned META_BITS = 12;
    // The symbol and the length for all values of 12 bits
    static constexpr std::array<std::pair<quint8, quint8>, size_t{ 1 } << META_BITS> META = []
    {
        std::array<std::pair<quint8, quint8>, size_t{ 1 } << META_BITS> table{};
        for(size_t symbol = 0; symbol < NStuffItTables::META_SYMBOLS; symbol++)
        {
            const unsigned length = NStuffItTables::META_LENGTHS[symbol];
            for(size_t value = NStuffItTables::META_CODES[symbol]; value < table.size(); value += size_t{ 1 } << length)
            {
                table[value] = { static_cast<quint8>(symbol), static_cast<quint8>(length) };
            }
        }
        return table;
    }();
    qint32 length = 0;
    for(size_t index = 0; index < lengths.size();)
    {
        this->bits.Fill();
        const auto [symbol, size] = META[ReverseBits(this->bits.Peek(META_BITS), META_BITS)];
        if(size == 0)
        {
            ThrowDamaged();
        }
        this->bits.Drop(size);
        size_t repeat = 1;
        if(symbol < NO_CODE)
        {
            length = symbol + 1;
        }
        else if(symbol == NO_CODE)
        {
            length = -1; // The next steps count from here.
        }
        else if(symbol == LONGER)
        {
            length++;
        }
        else if(symbol == SHORTER)
        {
            length--;
        }
        else
        {
            constexpr unsigned SHORT_BITS = 3;
            constexpr unsigned REPEAT_BITS = 6;
            constexpr size_t SHORT_BASE = 3;
            constexpr size_t REPEAT_BASE = 11;
            repeat = symbol == REPEAT_ONE ? 1 + ReadNumber(1) : symbol == REPEAT_SHORT ? SHORT_BASE + ReadNumber(SHORT_BITS)
                                                                                       : REPEAT_BASE + ReadNumber(REPEAT_BITS);
        }
        static_assert(REPEAT_LONG == NStuffItTables::META_SYMBOLS - 1);
        if(length > static_cast<qint32>(MAX_CODE_BITS) || repeat > lengths.size() - index)
        {
            ThrowDamaged();
        }
        std::ranges::fill(lengths.subspan(index, repeat), static_cast<quint8>(std::max(length, 0)));
        index += repeat;
    }
}

void NStuffItDecoder::Decode()
{
    if(!this->hasHeader)
    {
        this->hasHeader = true;
        if(this->leftSize > 0)
        {
            ReadHeader();
        }
    }
    while(this->writePos < this->writeLimit)
    {
        if(this->leftSize == 0)
        {
            this->isFinished = true;
            break;
        }
        this->bits.Fill();
        const quint32 symbol = this->symbolTables[this->isAfterMatch ? 1 : 0].Decode(this->bits);
        this->isAfterMatch = symbol >= BYTE_VALUES;
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos] = static_cast<quint8>(symbol);
            this->writePos++;
            this->leftSize--;
            continue;
        }
        if(symbol == END)
        {
            ThrowDamaged(); // before all data is there
        }
        const size_t length = symbol < MEDIUM_MATCH ? symbol - BYTE_VALUES + MIN_MATCH : LONG_BASE + ReadNumber(symbol == LONG_MATCH ? LONG_BITS : MEDIUM_BITS);
        this->bits.Fill();
        const unsigned offsetBits = this->offsetTable.Decode(this->bits);
        const size_t offset = offsetBits == 0 ? 0 : (size_t{ 1 } << (offsetBits - 1)) + ReadNumber(offsetBits - 1);
        const size_t count = static_cast<size_t>(std::min<quint64>(length, this->leftSize));
        CopyMatch(offset + 1, count);
        this->leftSize -= count;
        this->bits.CheckEnd();
    }
}

}
