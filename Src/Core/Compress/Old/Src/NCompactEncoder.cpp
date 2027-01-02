#include "NCompactEncoder.h"

#include "NHuffmanLengths.h"
#include "NLazyParser.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_DISTANCE = 8191;
constexpr quint32 MAX_MATCH = 63;
constexpr unsigned MAX_CODE_BITS = 15;
constexpr unsigned LOW_BITS = 6;

template <size_t SYMBOLS>
struct NCode
{
    std::array<quint32, SYMBOLS> counts{};
    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint32, SYMBOLS> codes{};

    void Make(NMsbBitWriter& writer)
    {
        // Old programs do not expect a code with less than two symbols.
        this->counts[0] = std::max(this->counts[0], 1U);
        this->counts[1] = std::max(this->counts[1], 1U);
        NHuffmanLengths::Make(this->counts, MAX_CODE_BITS, this->lengths);
        NHuffmanLengths::MakeCodes(this->lengths, this->codes);
        constexpr unsigned LENGTH_BITS = 4;
        writer.Write(SYMBOLS / 2, 8);
        for(const quint8 length : this->lengths)
        {
            writer.Write(length, LENGTH_BITS);
        }
    }

    void Write(NMsbBitWriter& writer, const size_t symbol) const
    {
        writer.Write(this->codes[symbol], this->lengths[symbol]);
    }
};

}

NCompactEncoder::NCompactEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NCompactEncoder::GetBlockSize() const
{
    return 512 * 1024;
}

size_t NCompactEncoder::GetHistorySize() const
{
    return 1; // The run lengths of the data before are not known here, so there are no matches with it.
}

std::vector<quint8> NCompactEncoder::EncodeRuns(const std::span<const quint8> data, const std::optional<quint8> last, const bool isLast)
{
    constexpr quint8 FIRST_MARK = 0x81;
    constexpr quint8 SECOND_MARK = 0x82;
    constexpr size_t MIN_RUN = 4;
    constexpr size_t MAX_RUN = 255;
    std::vector<quint8> out;
    out.reserve(data.size() + data.size() / 16);
    // What the first mark means depends on the next byte, so each piece of data leaves one at its end to the next piece.
    size_t pos = 0;
    bool isWaiting = last == FIRST_MARK;
    while(pos < data.size() || isWaiting)
    {
        const quint8 byte = isWaiting ? FIRST_MARK : data[pos];
        pos += isWaiting ? 0 : 1;
        isWaiting = false;
        if(byte == FIRST_MARK && pos == data.size())
        {
            if(isLast)
            {
                out.push_back(byte);
            }
            break;
        }
        if(byte == FIRST_MARK && data[pos] == SECOND_MARK)
        {
            out.insert(out.end(), { FIRST_MARK, SECOND_MARK, 0 });
            pos++;
            continue;
        }
        size_t count = 1;
        while(byte != FIRST_MARK && pos < data.size() && data[pos] == byte && count < MAX_RUN)
        {
            count++;
            pos++;
        }
        out.push_back(byte);
        if(count >= MIN_RUN)
        {
            out.insert(out.end(), { FIRST_MARK, SECOND_MARK, static_cast<quint8>(count) });
        }
        else
        {
            out.insert(out.end(), count - 1, byte);
        }
    }
    return out;
}

NOrderedPool::NStep NCompactEncoder::Encode(const std::span<const quint8> data, const size_t historySize, const bool isLast, NByteSink& sink)
{
    constexpr quint32 BLOCK_COST = 0x1FFF0;
    constexpr quint32 BYTE_COST = 2;
    constexpr quint32 MATCH_COST = 3;
    const std::vector<quint8> runs = EncodeRuns(data.subspan(historySize), historySize > 0 ? std::optional(data[historySize - 1]) : std::nullopt, isLast);
    std::vector<NToken> found;
    found.reserve(runs.size() / 3);
    NLazyParser::Parse(
        std::span(runs), 0, MAX_DISTANCE, MAX_MATCH, this->level, [&found, &runs](const size_t pos)
        {
            found.push_back({ runs[pos], 0 });
        },
        [&found](const NMatch& match)
        {
            found.push_back({ static_cast<quint8>(match.length), static_cast<quint16>(match.distance) });
        });
    Advance(data.size() - historySize);
    return [this, &sink, found = std::move(found)]
    {
        for(const NToken& token : found)
        {
            this->tokens.push_back(token);
            this->blockCost += token.distance == 0 ? BYTE_COST : MATCH_COST;
            if(this->blockCost >= BLOCK_COST)
            {
                WriteBlock(sink);
            }
        }
    };
}

void NCompactEncoder::Finish(NByteSink& sink)
{
    if(!this->tokens.empty())
    {
        WriteBlock(sink);
    }
}

void NCompactEncoder::WriteBlock(NByteSink& sink)
{
    constexpr size_t BYTE_SYMBOLS = 256;
    constexpr size_t LENGTH_SYMBOLS = 64;
    constexpr size_t OFFSET_SYMBOLS = 128;
    NCode<BYTE_SYMBOLS> byteCode;
    NCode<LENGTH_SYMBOLS> lengthCode;
    NCode<OFFSET_SYMBOLS> offsetCode;
    for(const NToken& token : this->tokens)
    {
        if(token.distance == 0)
        {
            byteCode.counts[token.length]++;
        }
        else
        {
            lengthCode.counts[token.length]++;
            offsetCode.counts[static_cast<size_t>(token.distance >> LOW_BITS)]++;
        }
    }
    NMsbBitWriter writer;
    byteCode.Make(writer);
    lengthCode.Make(writer);
    offsetCode.Make(writer);
    writer.Align();
    sink.Write(writer.TakeBytes());
    for(const NToken& token : this->tokens)
    {
        writer.Write(token.distance == 0 ? 1 : 0, 1);
        if(token.distance == 0)
        {
            byteCode.Write(writer, token.length);
        }
        else
        {
            lengthCode.Write(writer, token.length);
            offsetCode.Write(writer, static_cast<size_t>(token.distance >> LOW_BITS));
            writer.Write(token.distance & ((1U << LOW_BITS) - 1), LOW_BITS);
        }
    }
    writer.Align();
    // The program reads two bytes at a time, and has always read some too far.
    std::vector<quint8> bytes = writer.TakeBytes();
    bytes.resize(bytes.size() + (bytes.size() % 2 != 0 ? 3 : 2));
    sink.Write(bytes);
    this->tokens.clear();
    this->blockCost = 0;
}

}
