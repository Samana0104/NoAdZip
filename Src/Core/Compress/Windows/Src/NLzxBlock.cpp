#include "NLzxBlock.h"

#include <QtEndian>

#include "NHuffmanLengths.h"
#include "NMatchFinder.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MIN_MATCH = 2;
constexpr quint32 MAX_MATCH = 257;
constexpr quint32 LONG_LENGTH = 7; // longer matches need the second code
constexpr size_t REPEAT_COUNT = 3;
constexpr size_t BYTE_VALUES = 256;
constexpr size_t IMAGE_SLOTS = 30; // for a window of 32 KB
constexpr size_t HELP_SLOTS = 32;  // for a window of 64 KB
constexpr size_t MAIN_SYMBOLS = BYTE_VALUES + HELP_SLOTS * 8;
constexpr size_t LENGTH_SYMBOLS = 249;
constexpr size_t ALIGNED_SYMBOLS = 8;
constexpr unsigned ALIGNED_BITS = 3;
constexpr size_t PRE_SYMBOLS = 20;
constexpr unsigned MAX_CODE_BITS = 16;
constexpr unsigned MAX_ALIGNED_BITS = 7;
constexpr unsigned MAX_PRE_BITS = 15;
constexpr quint32 KIND_VERBATIM = 1;
constexpr quint32 KIND_ALIGNED = 2;

template <size_t SIZE>
struct NCode
{
    std::array<quint32, SIZE> counts{};
    std::array<quint8, SIZE> lengths{};
    std::array<quint32, SIZE> codes{};

    void Make(unsigned maxBits)
    {
        // Readers refuse a code with a single symbol.
        if(std::ranges::count(this->counts, 0U) == SIZE - 1)
        {
            this->counts[this->counts[0] > 0 ? 1 : 0] = 1;
        }
        NHuffmanLengths::Make(this->counts, maxBits, this->lengths);
        NHuffmanLengths::MakeCodes(this->lengths, this->codes);
    }

    void Write(NMsbBitWriter& writer, size_t symbol) const
    {
        writer.Write(this->codes[symbol], this->lengths[symbol]);
    }
};

struct NToken
{
    static constexpr quint16 NO_LENGTH = 0xFFFF;

    quint16 mainSymbol = 0;
    quint16 lengthSymbol = NO_LENGTH;
    quint16 extra = 0;
    quint8 extraBits = 0;
};

// Calls in x86 code get absolute addresses, which repeat more often. The reader always undoes this.
void TranslateCalls(std::span<quint8> data)
{
    constexpr quint8 CALL_OPCODE = 0xE8;
    constexpr size_t CALL_SIZE = 5;
    constexpr size_t MIN_TAIL = 10; // the last bytes are never changed
    constexpr qint64 IMAGE_SIZE = 12000000;
    for(size_t pos = 0; pos + MIN_TAIL < data.size();)
    {
        if(data[pos] != CALL_OPCODE)
        {
            pos++;
            continue;
        }
        const qint64 position = static_cast<qint64>(pos);
        const qint64 relative = qFromLittleEndian<qint32>(data.data() + pos + 1);
        if(relative >= -position && relative < IMAGE_SIZE)
        {
            const qint64 absolute = relative < IMAGE_SIZE - position ? relative + position : relative - IMAGE_SIZE;
            qToLittleEndian(static_cast<quint32>(absolute), data.data() + pos + 1);
        }
        pos += CALL_SIZE;
    }
}

class NLzxBlockWriter final
{
public:
    NLzxBlockWriter(std::span<const quint8> data, NPackLevel level, bool isImage)
        : data(data)
        , level(level)
        , isImage(isImage)
        , finder(data, MakeSettings(level, isImage))
    {
        this->tokens.reserve(data.size());
    }

    // Returns the packed data of each frame.
    [[nodiscard]] std::vector<std::vector<quint8>> Run()
    {
        FindTokens();
        this->mainCode.Make(MAX_CODE_BITS);
        this->lengthCode.Make(MAX_CODE_BITS);
        this->alignedCode.Make(MAX_ALIGNED_BITS);
        const bool isAligned = IsAlignedSmaller();

        NMsbBitWriter writer;
        if(!this->isImage)
        {
            writer.Write(0, 1); // The addresses in x86 code stay as they are.
        }
        writer.Write(isAligned ? KIND_ALIGNED : KIND_VERBATIM, 3);
        WriteSize(writer);
        if(isAligned)
        {
            for(const quint8 length : this->alignedCode.lengths)
            {
                writer.Write(length, 3);
            }
        }
        const std::span<const quint8> mainLengths(this->mainCode.lengths);
        WriteLengths(writer, mainLengths.first(BYTE_VALUES));
        WriteLengths(writer, mainLengths.subspan(BYTE_VALUES, (this->isImage ? IMAGE_SLOTS : HELP_SLOTS) * 8));
        WriteLengths(writer, this->lengthCode.lengths);

        std::vector<std::vector<quint8>> frames;
        this->frameEnds.push_back(this->tokens.size());
        size_t index = 0;
        for(const size_t frameEnd : this->frameEnds)
        {
            for(; index < frameEnd; index++)
            {
                WriteToken(writer, this->tokens[index], isAligned);
            }
            frames.push_back(TakeFrame(writer));
        }
        return frames;
    }

private:
    [[nodiscard]] static NChainFinder::NSettings MakeSettings(NPackLevel level, bool isImage)
    {
        NChainFinder::NSettings settings;
        settings.windowSize = static_cast<quint32>((isImage ? NLzxBlock::MAX_SIZE : NLzxBlock::HELP_FRAMES * NLzxBlock::FRAME_SIZE) - REPEAT_COUNT);
        settings.maxLength = MAX_MATCH;
        settings.canUseThreeBytes = true;
        switch(level)
        {
        case NPackLevel::FAST:
            settings.depth = 8;
            settings.niceLength = 32;
            break;
        case NPackLevel::NORMAL:
            settings.depth = 48;
            settings.niceLength = 128;
            break;
        case NPackLevel::BEST:
            settings.depth = 512;
            settings.niceLength = MAX_MATCH;
            break;
        }
        return settings;
    }

    void WriteSize(NMsbBitWriter& writer) const
    {
        const quint32 size = static_cast<quint32>(this->data.size());
        if(!this->isImage)
        {
            writer.Write(size, 24);
        }
        else if(size == NLzxBlock::MAX_SIZE)
        {
            writer.Write(1, 1);
        }
        else
        {
            writer.Write(0, 1);
            writer.Write(size, 16);
        }
    }

    [[nodiscard]] static std::vector<quint8> TakeFrame(NMsbBitWriter& writer)
    {
        // The bits come in words of 16 bits.
        writer.Align();
        std::vector<quint8> bytes = writer.TakeBytes();
        bytes.resize((bytes.size() + 1) / 2 * 2);
        for(size_t index = 0; index < bytes.size(); index += 2)
        {
            std::swap(bytes[index], bytes[index + 1]);
        }
        return bytes;
    }

    // The longest match with one of the last distances. They cost much less than others.
    [[nodiscard]] NMatch FindRepeat(size_t pos) const
    {
        NMatch best;
        const size_t limit = GetLimit(pos);
        for(const quint32 distance : this->repeats)
        {
            if(distance <= pos)
            {
                const quint32 length = static_cast<quint32>(NMatchFinder::CountEqual(this->data.data() + pos - distance, this->data.data() + pos, limit));
                if(length >= MIN_MATCH && length > best.length)
                {
                    best = { length, distance };
                }
            }
        }
        return best;
    }

    // Matches do not cross the end of a frame.
    [[nodiscard]] size_t GetLimit(size_t pos) const
    {
        const size_t limit = std::min({ size_t{ MAX_MATCH }, this->data.size() - pos, NLzxBlock::FRAME_SIZE - pos % NLzxBlock::FRAME_SIZE });
        return limit;
    }

    // The better of the matches at a position. Its worth is about the number of bits that it saves.
    [[nodiscard]] std::pair<NMatch, int> FindBest(size_t pos)
    {
        constexpr int LITERAL_BITS = 6;
        constexpr int SYMBOL_BITS = 7;
        const NMatch repeat = FindRepeat(pos);
        NMatch match = this->finder.Find(pos, std::max(repeat.length, MIN_MATCH));
        match.length = std::min(match.length, static_cast<quint32>(GetLimit(pos)));
        const int repeatWorth = static_cast<int>(repeat.length) * LITERAL_BITS - SYMBOL_BITS;
        const int matchWorth = static_cast<int>(match.length) * LITERAL_BITS - SYMBOL_BITS - static_cast<int>(std::bit_width(match.distance));
        const std::pair<NMatch, int> best = matchWorth > repeatWorth ? std::pair(match, matchWorth) : std::pair(repeat, repeatWorth);
        return best;
    }

    // shortcut: takes a match unless the next one is better, a search for the cheapest way would save some percent more
    void FindTokens()
    {
        size_t pos = 0;
        std::pair<NMatch, int> best = FindBest(pos);
        while(pos < this->data.size())
        {
            if(pos == (this->frameEnds.size() + 1) * NLzxBlock::FRAME_SIZE)
            {
                this->frameEnds.push_back(this->tokens.size());
            }
            if(best.second <= 0)
            {
                AddLiteral(this->data[pos++]);
                best = pos < this->data.size() ? FindBest(pos) : best;
                continue;
            }
            if(this->level != NPackLevel::FAST && best.first.length < MAX_MATCH && pos + 1 < this->data.size())
            {
                const std::pair<NMatch, int> next = FindBest(pos + 1);
                if(next.second > best.second)
                {
                    AddLiteral(this->data[pos++]);
                    best = next;
                    continue;
                }
            }
            AddMatch(best.first);
            pos += best.first.length;
            best = pos < this->data.size() ? FindBest(pos) : best;
        }
    }

    void AddLiteral(quint8 value)
    {
        this->mainCode.counts[value]++;
        this->tokens.push_back({ value });
    }

    void AddMatch(const NMatch& match)
    {
        NToken token;
        size_t slot = static_cast<size_t>(std::ranges::find(this->repeats, match.distance) - this->repeats.begin());
        if(slot < REPEAT_COUNT)
        {
            std::swap(this->repeats[0], this->repeats[slot]);
        }
        else
        {
            const quint32 value = match.distance + REPEAT_COUNT - 1;
            slot = value;
            if(value >= 4)
            {
                token.extraBits = static_cast<quint8>(std::bit_width(value) - 2);
                token.extra = static_cast<quint16>(value & ((1U << token.extraBits) - 1));
                slot = token.extraBits * size_t{ 2 } + (value >> token.extraBits);
            }
            if(token.extraBits >= ALIGNED_BITS)
            {
                this->alignedCode.counts[token.extra % ALIGNED_SYMBOLS]++;
            }
            this->repeats = { match.distance, this->repeats[0], this->repeats[1] };
        }
        const quint32 length = match.length - MIN_MATCH;
        token.mainSymbol = static_cast<quint16>(BYTE_VALUES + slot * 8 + std::min(length, LONG_LENGTH));
        this->mainCode.counts[token.mainSymbol]++;
        if(length >= LONG_LENGTH)
        {
            token.lengthSymbol = static_cast<quint16>(length - LONG_LENGTH);
            this->lengthCode.counts[token.lengthSymbol]++;
        }
        this->tokens.push_back(token);
    }

    // The lowest bits of the distances can have a code of their own.
    [[nodiscard]] bool IsAlignedSmaller() const
    {
        size_t plainBits = 0;
        size_t codedBits = ALIGNED_SYMBOLS * 3; // the lengths of the codes
        for(size_t symbol = 0; symbol < ALIGNED_SYMBOLS; symbol++)
        {
            plainBits += size_t{ this->alignedCode.counts[symbol] } * ALIGNED_BITS;
            codedBits += size_t{ this->alignedCode.counts[symbol] } * this->alignedCode.lengths[symbol];
        }
        return codedBits < plainBits;
    }

    static void WriteLengths(NMsbBitWriter& writer, std::span<const quint8> lengths)
    {
        constexpr quint32 LENGTH_VALUES = 17;
        constexpr quint8 SHORT_ZEROS = 17;
        constexpr quint8 LONG_ZEROS = 18;
        constexpr quint8 SAME = 19;
        constexpr size_t MIN_SHORT = 4;
        constexpr size_t MIN_LONG = 20;
        struct NStep
        {
            quint8 symbol = 0;
            quint8 extraBits = 0;
            quint8 extra = 0;
        };
        std::vector<NStep> steps;
        for(size_t index = 0; index < lengths.size();)
        {
            // Lengths are stored as differences to the previous block. This is the only block, so those are 0.
            const quint8 symbol = static_cast<quint8>((LENGTH_VALUES - lengths[index]) % LENGTH_VALUES);
            size_t run = 1;
            while(index + run < lengths.size() && lengths[index + run] == lengths[index])
            {
                run++;
            }
            if(run < MIN_SHORT)
            {
                run = 1;
                steps.push_back({ symbol });
            }
            else if(symbol != 0)
            {
                run = std::min(run, MIN_SHORT + 1);
                steps.push_back({ SAME, 1, static_cast<quint8>(run - MIN_SHORT) });
                steps.push_back({ symbol });
            }
            else if(run < MIN_LONG)
            {
                steps.push_back({ SHORT_ZEROS, 4, static_cast<quint8>(run - MIN_SHORT) });
            }
            else
            {
                run = std::min(run, MIN_LONG + 31);
                steps.push_back({ LONG_ZEROS, 5, static_cast<quint8>(run - MIN_LONG) });
            }
            index += run;
        }
        NCode<PRE_SYMBOLS> code;
        for(const NStep& step : steps)
        {
            code.counts[step.symbol]++;
        }
        code.Make(MAX_PRE_BITS);
        for(const quint8 length : code.lengths)
        {
            writer.Write(length, 4);
        }
        for(const NStep& step : steps)
        {
            code.Write(writer, step.symbol);
            writer.Write(step.extra, step.extraBits);
        }
    }

    void WriteToken(NMsbBitWriter& writer, const NToken& token, bool isAligned) const
    {
        this->mainCode.Write(writer, token.mainSymbol);
        if(token.lengthSymbol != NToken::NO_LENGTH)
        {
            this->lengthCode.Write(writer, token.lengthSymbol);
        }
        if(isAligned && token.extraBits >= ALIGNED_BITS)
        {
            writer.Write(token.extra >> ALIGNED_BITS, token.extraBits - ALIGNED_BITS);
            this->alignedCode.Write(writer, token.extra % ALIGNED_SYMBOLS);
        }
        else
        {
            writer.Write(token.extra, token.extraBits);
        }
    }

    std::span<const quint8> data;
    NPackLevel level;
    bool isImage;
    NChainFinder finder;
    std::array<quint32, REPEAT_COUNT> repeats{ 1, 1, 1 };
    std::vector<NToken> tokens;
    std::vector<size_t> frameEnds; // positions in the tokens
    NCode<MAIN_SYMBOLS> mainCode;
    NCode<LENGTH_SYMBOLS> lengthCode;
    NCode<ALIGNED_SYMBOLS> alignedCode;
};

}

std::vector<quint8> NLzxBlock::Pack(std::span<const quint8> data, NPackLevel level)
{
    std::vector<quint8> translated(data.begin(), data.end());
    TranslateCalls(translated);
    std::vector<quint8> packed = NLzxBlockWriter(translated, level, true).Run().front();
    if(packed.size() >= data.size())
    {
        packed.clear();
    }
    return packed;
}

std::vector<std::vector<quint8>> NLzxBlock::PackHelp(std::span<const quint8> data, NPackLevel level)
{
    std::vector<std::vector<quint8>> frames = NLzxBlockWriter(data, level, false).Run();
    return frames;
}

}
