#include "NMasherPacker.h"

#include "NHuffmanLengths.h"
#include "NLazyParser.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_DISTANCE = 8191;
constexpr quint32 MAX_MATCH = 256;
constexpr quint32 BYTE_VALUES = 256;
constexpr size_t CODE_SYMBOLS = 510;
constexpr size_t DISTANCE_SYMBOLS = 15;

template <size_t SYMBOLS>
struct NCode
{
    std::array<quint32, SYMBOLS> counts{};
    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint32, SYMBOLS> codes{};

    void Make(NMsbBitWriter& writer, const unsigned countBits, const unsigned lengthBits)
    {
        constexpr unsigned MAX_CODE_BITS = 15;
        const auto isUsed = [](const quint32 count)
        {
            return count > 0;
        };
        if(std::ranges::count_if(this->counts, isUsed) < 2)
        {
            // The only symbol takes no bits.
            const auto symbol = std::ranges::find_if(this->counts, isUsed);
            writer.Write(0, countBits);
            writer.Write(symbol == this->counts.end() ? 0 : static_cast<quint32>(symbol - this->counts.begin()), countBits);
            return;
        }
        NHuffmanLengths::Make(this->counts, MAX_CODE_BITS, this->lengths);
        NHuffmanLengths::MakeCodes(this->lengths, this->codes);
        writer.Write(static_cast<quint32>(SYMBOLS), countBits);
        for(const quint8 length : this->lengths)
        {
            writer.Write(length, lengthBits);
        }
    }

    void Write(NMsbBitWriter& writer, const size_t symbol) const
    {
        writer.Write(this->codes[symbol], this->lengths[symbol]);
    }
};

}

std::vector<quint8> NMasherPacker::Pack(const std::span<const quint8> track, const NPackLevel level)
{
    std::vector<NMatch> tokens; // A literal has no distance, and its length is the byte.
    NLazyParser::Parse(
        track, 0, MAX_DISTANCE, MAX_MATCH, level, [&tokens, track](const size_t pos)
        {
            tokens.push_back({ track[pos], 0 });
        },
        [&tokens](const NMatch& match)
        {
            tokens.push_back(match);
        });
    const auto getSymbol = [](const NMatch& token) -> size_t
    {
        return token.distance == 0 ? token.length : BYTE_VALUES + token.length - NLazyParser::MIN_MATCH;
    };
    const auto getBits = [](const NMatch& token) -> unsigned
    {
        return static_cast<unsigned>(std::bit_width(token.distance - 1));
    };
    NCode<CODE_SYMBOLS> mainCode;
    NCode<DISTANCE_SYMBOLS> distanceCode;
    for(const NMatch& token : tokens)
    {
        mainCode.counts[getSymbol(token)]++;
        if(token.distance != 0)
        {
            distanceCode.counts[getBits(token)]++;
        }
    }
    NMsbBitWriter writer;
    mainCode.Make(writer, 9, 5);
    distanceCode.Make(writer, 5, 4);
    for(const NMatch& token : tokens)
    {
        mainCode.Write(writer, getSymbol(token));
        if(token.distance != 0)
        {
            const unsigned bits = getBits(token);
            distanceCode.Write(writer, bits);
            if(bits > 1)
            {
                writer.Write((token.distance - 1) & ((1U << (bits - 1)) - 1), bits - 1); // The highest bit is known.
            }
        }
    }
    writer.Align();
    return writer.TakeBytes();
}

}
