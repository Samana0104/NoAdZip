#include "NLzhEncoder.h"

#include "NHuffmanLengths.h"
#include "NLazyParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_MATCH = 256;
constexpr quint32 FIRST_LENGTH_SYMBOL = 256;
constexpr size_t CODE_SYMBOLS = 510; // 256 bytes and the match lengths 3 to 256
constexpr size_t LENGTH_SYMBOLS = 19;
constexpr size_t MAX_OFFSET_SYMBOLS = 17;
constexpr unsigned CODE_COUNT_BITS = 9;
constexpr unsigned LENGTH_COUNT_BITS = 5;
constexpr unsigned BLOCK_COUNT_BITS = 16;
constexpr unsigned MAX_CODE_BITS = 16;
constexpr size_t BLOCK_TOKENS = 24 * 1024;

// A literal if distance is 0. Then length holds the byte.
struct NToken
{
    quint16 length;
    quint16 distance;

    [[nodiscard]] quint32 GetSymbol() const
    {
        return this->distance == 0 ? this->length : FIRST_LENGTH_SYMBOL + this->length - NLazyParser::MIN_MATCH;
    }

    // Only for matches
    [[nodiscard]] unsigned GetOffsetSymbol() const
    {
        return static_cast<unsigned>(std::bit_width(this->distance - 1U));
    }
};

// A Huffman code. If there is only one symbol, it takes no bits.
template <size_t SYMBOLS>
struct NCode
{
    std::array<quint32, SYMBOLS> counts{};
    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint32, SYMBOLS> codes{};
    std::optional<quint32> single;

    void Make()
    {
        const auto used = std::ranges::count_if(this->counts, [](quint32 count)
                                                {
                                                    return count > 0;
                                                });
        if(used <= 1)
        {
            const auto symbol = std::ranges::find_if(this->counts, [](quint32 count)
                                                     {
                                                         return count > 0;
                                                     });
            this->single = symbol == this->counts.end() ? 0 : static_cast<quint32>(symbol - this->counts.begin());
            return;
        }
        NHuffmanLengths::Make(this->counts, MAX_CODE_BITS, this->lengths);
        NHuffmanLengths::MakeCodes(this->lengths, this->codes);
    }

    [[nodiscard]] size_t GetUsedCount() const
    {
        size_t count = SYMBOLS;
        while(count > 0 && this->lengths[count - 1] == 0)
        {
            count--;
        }
        return count;
    }

    void Write(NMsbBitWriter& writer, quint32 symbol) const
    {
        if(!this->single)
        {
            writer.Write(this->codes[symbol], this->lengths[symbol]);
        }
    }

    // Writes the lengths as they are. gapPos: after this many, up to three without a code are left out.
    void WriteLengths(NMsbBitWriter& writer, unsigned countBits, std::optional<size_t> gapPos) const
    {
        constexpr unsigned LENGTH_BITS = 3;
        constexpr quint32 LONG_LENGTH = 7;
        constexpr size_t MAX_GAP = 3;
        if(this->single)
        {
            writer.Write(0, countBits);
            writer.Write(*this->single, countBits);
            return;
        }
        const size_t count = GetUsedCount();
        writer.Write(static_cast<quint32>(count), countBits);
        size_t index = 0;
        while(index < count)
        {
            const quint32 length = this->lengths[index];
            writer.Write(std::min(length, LONG_LENGTH), LENGTH_BITS);
            if(length >= LONG_LENGTH)
            {
                // One bit for each more, then a zero
                const unsigned rest = length - LONG_LENGTH;
                writer.Write(((1U << rest) - 1) << 1, rest + 1);
            }
            index++;
            if(index == gapPos)
            {
                size_t gap = 0;
                while(gap < MAX_GAP && this->lengths[index + gap] == 0)
                {
                    gap++;
                }
                writer.Write(static_cast<quint32>(gap), 2);
                index += gap;
            }
        }
    }
};

// The lengths of the main code are packed with a code of their own.
void WriteMainCode(NMsbBitWriter& writer, const NCode<CODE_SYMBOLS>& code)
{
    constexpr size_t GAP_POS = 3;
    struct NItem
    {
        quint32 symbol;
        unsigned extraBits;
        quint32 extra;
    };
    if(code.single)
    {
        writer.Write(0, LENGTH_COUNT_BITS);
        writer.Write(0, LENGTH_COUNT_BITS);
        writer.Write(0, CODE_COUNT_BITS);
        writer.Write(*code.single, CODE_COUNT_BITS);
        return;
    }
    // 0: no code. 1: 3 to 18 times. 2: 20 times and more. Larger ones are lengths plus 2.
    constexpr size_t SHORT_RUN = 3;
    constexpr size_t LONG_RUN = 20;
    constexpr size_t MAX_SHORT_RUN = 18;
    std::vector<NItem> items;
    const size_t count = code.GetUsedCount();
    size_t index = 0;
    while(index < count)
    {
        if(code.lengths[index] != 0)
        {
            items.push_back({ code.lengths[index] + 2U, 0, 0 });
            index++;
            continue;
        }
        size_t run = 0;
        while(index < count && code.lengths[index] == 0)
        {
            run++;
            index++;
        }
        if(run >= LONG_RUN)
        {
            items.push_back({ 2, CODE_COUNT_BITS, static_cast<quint32>(run - LONG_RUN) });
            run = 0;
        }
        else if(run >= SHORT_RUN)
        {
            const size_t part = std::min(run, MAX_SHORT_RUN);
            items.push_back({ 1, 4, static_cast<quint32>(part - SHORT_RUN) });
            run -= part;
        }
        items.insert(items.end(), run, NItem{ 0, 0, 0 });
    }

    NCode<LENGTH_SYMBOLS> lengthCode;
    for(const NItem& item : items)
    {
        lengthCode.counts[item.symbol]++;
    }
    lengthCode.Make();
    lengthCode.WriteLengths(writer, LENGTH_COUNT_BITS, GAP_POS);
    writer.Write(static_cast<quint32>(count), CODE_COUNT_BITS);
    for(const NItem& item : items)
    {
        lengthCode.Write(writer, item.symbol);
        writer.Write(item.extra, item.extraBits);
    }
}

void WriteBlock(NMsbBitWriter& writer, std::span<const NToken> tokens, unsigned offsetCountBits)
{
    NCode<CODE_SYMBOLS> mainCode;
    NCode<MAX_OFFSET_SYMBOLS> offsetCode;
    for(const NToken& token : tokens)
    {
        mainCode.counts[token.GetSymbol()]++;
        if(token.distance != 0)
        {
            offsetCode.counts[token.GetOffsetSymbol()]++;
        }
    }
    mainCode.Make();
    offsetCode.Make();
    writer.Write(static_cast<quint32>(tokens.size()), BLOCK_COUNT_BITS);
    WriteMainCode(writer, mainCode);
    offsetCode.WriteLengths(writer, offsetCountBits, std::nullopt);
    for(const NToken& token : tokens)
    {
        mainCode.Write(writer, token.GetSymbol());
        if(token.distance != 0)
        {
            const unsigned symbol = token.GetOffsetSymbol();
            offsetCode.Write(writer, symbol);
            if(symbol > 1)
            {
                // The highest bit is known.
                writer.Write((token.distance - 1U) & ((1U << (symbol - 1)) - 1), symbol - 1);
            }
        }
    }
}

}

NLzhEncoder::NStyle NLzhEncoder::GetStyle(unsigned windowBits)
{
    constexpr unsigned SMALL_BITS = 13;
    constexpr quint32 MAX_DISTANCE = 0xFFFF; // of a token
    return { std::min(1U << windowBits, MAX_DISTANCE), windowBits + 1, windowBits > SMALL_BITS ? 5U : 4U, false };
}

NLzhEncoder::NLzhEncoder(NPackLevel level, const NStyle& style)
    : level(level)
    , style(style)
{
}

size_t NLzhEncoder::GetBlockSize() const
{
    return 512 * 1024;
}

size_t NLzhEncoder::GetHistorySize() const
{
    return this->style.windowSize;
}

NOrderedPool::NStep NLzhEncoder::Encode(std::span<const quint8> data, size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    std::vector<NToken> tokens;
    tokens.reserve((data.size() - historySize) / 4);
    NLazyParser::Parse(
        data, historySize, this->style.windowSize, MAX_MATCH, this->level, [&tokens, data](size_t pos)
        {
            tokens.push_back({ data[pos], 0 });
        },
        [&tokens](const NMatch& match)
        {
            tokens.push_back({ static_cast<quint16>(match.length), static_cast<quint16>(match.distance) });
        });
    Advance(data.size() - historySize);
    auto part = std::make_shared<NMsbBitWriter>();
    for(size_t start = 0; start < tokens.size(); start += BLOCK_TOKENS)
    {
        WriteBlock(*part, std::span(tokens).subspan(start, std::min(BLOCK_TOKENS, tokens.size() - start)), this->style.offsetCountBits);
    }
    return [this, part, &sink]
    {
        this->bits.Append(*part);
        sink.Write(this->bits.TakeBytes());
    };
}

void NLzhEncoder::Finish(NByteSink& sink)
{
    if(this->style.hasEnd)
    {
        this->bits.Write(0, BLOCK_COUNT_BITS);
    }
    this->bits.Align();
    sink.Write(this->bits.TakeBytes());
}

}
