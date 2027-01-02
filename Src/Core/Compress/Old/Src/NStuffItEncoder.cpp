#include "NStuffItEncoder.h"

#include "NHuffmanLengths.h"
#include "NLazyParser.h"
#include "NStuffItTables.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_DISTANCE = 65535;
constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 MAX_SHORT_MATCH = 64;
constexpr quint32 MEDIUM_MATCH = 318; // The length follows in 10 bits.
constexpr quint32 END = 320;
constexpr quint32 LONG_BASE = 65;
constexpr unsigned MEDIUM_BITS = 10;
constexpr quint32 MAX_MATCH = LONG_BASE + (1U << MEDIUM_BITS) - 1;
constexpr unsigned MAX_CODE_BITS = 15;

quint32 GetLengthSymbol(const quint32 length)
{
    return length <= MAX_SHORT_MATCH ? BYTE_VALUES + length - NLazyParser::MIN_MATCH : MEDIUM_MATCH;
}

}

template <size_t SIZE>
void NStuffItEncoder::NCode<SIZE>::Make()
{
    // Old programs do not expect a code with less than two symbols.
    this->counts[0] = std::max(this->counts[0], 1U);
    this->counts[1] = std::max(this->counts[1], 1U);
    NHuffmanLengths::Make(this->counts, MAX_CODE_BITS, this->lengths);
    NHuffmanLengths::MakeReversedCodes(this->lengths, this->codes);
}

NStuffItEncoder::NStuffItEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NStuffItEncoder::GetBlockSize() const
{
    return 512 * 1024;
}

size_t NStuffItEncoder::GetHistorySize() const
{
    return MAX_DISTANCE;
}

NOrderedPool::NStep NStuffItEncoder::Encode(const std::span<const quint8> data, const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    constexpr size_t MAX_WAITING = 8 * 1024 * 1024; // tokens. Larger files go on with the codes of their start.
    std::vector<NToken> found;
    found.reserve((data.size() - historySize) / 4);
    NLazyParser::Parse(
        data, historySize, MAX_DISTANCE, MAX_MATCH, this->level, [&found, data](const size_t pos)
        {
            found.push_back({ data[pos], 0 });
        },
        [&found](const NMatch& match)
        {
            found.push_back({ static_cast<quint16>(match.length), static_cast<quint16>(match.distance) });
        });
    Advance(data.size() - historySize);
    return [this, &sink, found = std::move(found)]
    {
        this->tokens.insert(this->tokens.end(), found.begin(), found.end());
        if(!this->hasHeader && this->tokens.size() >= MAX_WAITING)
        {
            WriteHeader(true);
        }
        if(this->hasHeader)
        {
            WriteTokens(sink);
        }
    };
}

void NStuffItEncoder::Finish(NByteSink& sink)
{
    if(!this->hasHeader)
    {
        WriteHeader(false);
    }
    WriteTokens(sink);
    const NCode<SYMBOLS>& code = this->symbolCodes[this->isAfterMatch ? 1 : 0];
    this->writer.Write(code.codes[END], code.lengths[END]);
    this->writer.Align();
    sink.Write(this->writer.GetBytes());
    this->writer.GetBytes().clear();
}

void NStuffItEncoder::WriteHeader(const bool hasMore)
{
    constexpr size_t MIN_OFFSETS = 10;
    if(hasMore)
    {
        this->symbolCodes[0].counts.fill(1);
        this->symbolCodes[1].counts.fill(1);
        this->offsetCode.counts.fill(1);
    }
    bool wasMatch = false;
    for(const NToken& token : this->tokens)
    {
        std::array<quint32, SYMBOLS>& counts = this->symbolCodes[wasMatch ? 1 : 0].counts;
        wasMatch = token.distance != 0;
        counts[wasMatch ? GetLengthSymbol(token.length) : token.length]++;
        if(wasMatch)
        {
            this->offsetCode.counts[static_cast<size_t>(std::bit_width(token.distance - 1U))]++;
        }
    }
    this->symbolCodes[0].counts[END]++;
    this->symbolCodes[1].counts[END]++;
    this->symbolCodes[0].Make();
    this->symbolCodes[1].Make();
    this->offsetCode.Make();
    this->writer.Write(OFFSET_SYMBOLS - MIN_OFFSETS, 8);
    WriteLengths(this->symbolCodes[0].lengths);
    WriteLengths(this->symbolCodes[1].lengths);
    WriteLengths(this->offsetCode.lengths);
    this->hasHeader = true;
}

void NStuffItEncoder::WriteLengths(const std::span<const quint8> lengths)
{
    constexpr quint32 NO_CODE = 31;
    constexpr quint32 LONGER = 32;
    constexpr quint32 SHORTER = 33;
    constexpr quint32 REPEAT_ONE = 34;
    constexpr quint32 REPEAT_SHORT = 35;
    constexpr quint32 REPEAT_LONG = 36;
    constexpr size_t SHORT_BASE = 3;
    constexpr size_t MAX_SHORT = 10;
    constexpr size_t LONG_BASE_COUNT = 11;
    constexpr size_t MAX_LONG = 74;
    const auto write = [this](const quint32 symbol)
    {
        this->writer.Write(NStuffItTables::META_CODES[symbol], NStuffItTables::META_LENGTHS[symbol]);
    };
    quint8 last = 0;
    for(size_t index = 0; index < lengths.size();)
    {
        const quint8 length = lengths[index];
        size_t count = 1;
        while(index + count < lengths.size() && lengths[index + count] == length)
        {
            count++;
        }
        index += count;
        // The steps count from the last length, but not if there was no code.
        quint32 symbol = length == 0 ? NO_CODE : length - 1U;
        if(last > 0 && length == last + 1)
        {
            symbol = LONGER;
        }
        else if(length > 0 && length + 1 == last)
        {
            symbol = SHORTER;
        }
        write(symbol);
        last = length;
        count--;
        while(count >= LONG_BASE_COUNT)
        {
            const size_t part = std::min(count, MAX_LONG);
            write(REPEAT_LONG);
            this->writer.Write(static_cast<quint32>(part - LONG_BASE_COUNT), 6);
            count -= part;
        }
        if(count >= SHORT_BASE)
        {
            static_assert(MAX_SHORT == LONG_BASE_COUNT - 1);
            write(REPEAT_SHORT);
            this->writer.Write(static_cast<quint32>(count - SHORT_BASE), 3);
            count = 0;
        }
        if(count > 0)
        {
            write(REPEAT_ONE);
            this->writer.Write(static_cast<quint32>(count - 1), 1);
        }
    }
}

void NStuffItEncoder::WriteTokens(NByteSink& sink)
{
    for(const NToken& token : this->tokens)
    {
        const NCode<SYMBOLS>& code = this->symbolCodes[this->isAfterMatch ? 1 : 0];
        this->isAfterMatch = token.distance != 0;
        const quint32 symbol = this->isAfterMatch ? GetLengthSymbol(token.length) : token.length;
        this->writer.Write(code.codes[symbol], code.lengths[symbol]);
        if(!this->isAfterMatch)
        {
            continue;
        }
        if(symbol == MEDIUM_MATCH)
        {
            this->writer.Write(token.length - LONG_BASE, MEDIUM_BITS);
        }
        const quint32 offset = token.distance - 1U;
        const unsigned bits = static_cast<unsigned>(std::bit_width(offset));
        this->writer.Write(this->offsetCode.codes[bits], this->offsetCode.lengths[bits]);
        if(bits > 1)
        {
            // The highest bit is known.
            this->writer.Write(offset & ((1U << (bits - 1)) - 1), bits - 1);
        }
    }
    this->tokens.clear();
    // Whole groups of bytes are ready.
    sink.Write(this->writer.GetBytes());
    this->writer.GetBytes().clear();
}

}
