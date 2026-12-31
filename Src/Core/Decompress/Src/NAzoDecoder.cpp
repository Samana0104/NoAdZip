#include "NAzoDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 VERSION = 0x31;
constexpr quint32 MAX_BLOCK_SIZE = 256U * 1024 * 1024;
constexpr quint32 MIN_SAVING = 8; // blocks that would save less are stored without packing

constexpr size_t BYTE_BITS = 8;
constexpr size_t CODE_BITS = 7; // for distances, lengths, and the list of recent matches
constexpr size_t CODE_COUNT = size_t{ 1 } << CODE_BITS;

// Distances and lengths start with values that need no extra bits. After that, each group of codes needs one more bit.
template <quint32 FIRST_VALUE, quint32 PLAIN_CODES, quint32 GROUP_SIZE>
struct NCodeTable
{
    struct NItem
    {
        quint32 base;
        quint32 extraBits;
    };

    static constexpr auto ITEMS = []
    {
        std::array<NItem, CODE_COUNT> items{};
        quint32 value = FIRST_VALUE;
        for(quint32 code = 0; code < CODE_COUNT; code++)
        {
            const quint32 extraBits = code < PLAIN_CODES ? 0 : (code - PLAIN_CODES) / GROUP_SIZE;
            items[code] = { value, extraBits };
            value += quint32{ 1 } << extraBits;
        }
        return items;
    }();

    [[nodiscard]] static quint32 GetCode(quint32 value)
    {
        value -= FIRST_VALUE;
        quint32 code = value;
        if(value >= PLAIN_CODES)
        {
            value -= PLAIN_CODES;
            const quint32 extraBits = static_cast<quint32>(std::bit_width(value / GROUP_SIZE + 1)) - 1;
            const quint32 groupStart = ((quint32{ 1 } << extraBits) - 1) * GROUP_SIZE;
            code = PLAIN_CODES + extraBits * GROUP_SIZE + ((value - groupStart) >> extraBits);
        }
        return code;
    }
};

using NDistanceTable = NCodeTable<1, 16, 4>;
using NLengthTable = NCodeTable<2, 32, 8>;

// Predicts a bit from the last 8 bits of the same kind.
class NBitState final
{
public:
    [[nodiscard]] bool Decode(NAzoRange& range)
    {
        constexpr unsigned TOTAL_BITS = 12;
        constexpr quint32 TOTAL = 1U << TOTAL_BITS;
        constexpr unsigned SPEED = 6;
        quint16& prob = this->probs[this->state];
        const bool isOne = range.DecodeBit(prob, TOTAL_BITS);
        prob = static_cast<quint16>(isOne ? prob - (prob >> SPEED) : prob + ((TOTAL - prob) >> SPEED));
        this->state = static_cast<quint8>((this->state << 1) | (isOne ? 1 : 0));
        return isOne;
    }

    void Reset()
    {
        constexpr quint16 HALF = 1U << 11;
        this->probs.fill(HALF);
        this->state = 0;
    }

private:
    std::array<quint16, 256> probs{};
    quint8 state = 0;
};

// Numbers of BITS bits, decoded bit by bit. Each node of the tree has its own probability.
template <size_t BITS>
class NBitTree final
{
public:
    static constexpr unsigned TOTAL_BITS = 10;
    static constexpr quint32 TOTAL = 1U << TOTAL_BITS;
    static constexpr quint32 HALF = TOTAL / 2;

    [[nodiscard]] quint32 Decode(NAzoRange& range)
    {
        quint32 node = 1;
        for(size_t bit = 0; bit < BITS; bit++)
        {
            const bool isOne = range.DecodeBit(this->probs[node], TOTAL_BITS);
            Update(this->probs[node], isOne);
            node = (node << 1) | (isOne ? 1 : 0);
        }
        return node - (1U << BITS);
    }

    static inline void Update(quint16& prob, bool isOne)
    {
        constexpr unsigned SPEED = 4;
        prob = static_cast<quint16>(isOne ? prob - (prob >> SPEED) : prob + ((TOTAL - prob) >> SPEED));
    }

    void Reset()
    {
        this->probs.fill(HALF);
    }

    std::array<quint16, size_t{ 1 } << BITS> probs{};
};

// Decodes a number with a context. There is one tree for the exact context and one for a group of contexts.
// Both learn, and the one that was better so far is used.
template <size_t BITS, size_t CONTEXT_COUNT, unsigned GROUP_SHIFT>
class NPredictor final
{
public:
    [[nodiscard]] quint32 Decode(NAzoRange& range, quint32 context)
    {
        using NTree = NBitTree<BITS>;
        std::array<quint16, size_t{ 1 } << BITS>& exact = this->exactTrees[context].probs;
        std::array<quint16, size_t{ 1 } << BITS>& group = this->groupTrees[context >> GROUP_SHIFT].probs;
        const bool useExact = this->scores[context] >= 0;
        quint32 node = 1;
        quint32 exactChance = 1;
        quint32 groupChance = 1;
        for(size_t bit = 0; bit < BITS; bit++)
        {
            const bool isOne = range.DecodeBit(useExact ? exact[node] : group[node], NTree::TOTAL_BITS);
            NTree::Update(exact[node], isOne);
            NTree::Update(group[node], isOne);
            // How likely the decoded number was, for both trees. Keep the products within 32 bits.
            constexpr quint32 OVERFLOW_MASK = (NTree::TOTAL - 1) << (32 - NTree::TOTAL_BITS);
            if(((exactChance | groupChance) & OVERFLOW_MASK) != 0)
            {
                exactChance >>= NTree::TOTAL_BITS;
                groupChance >>= NTree::TOTAL_BITS;
            }
            exactChance *= isOne ? NTree::TOTAL - exact[node] : exact[node];
            groupChance *= isOne ? NTree::TOTAL - group[node] : group[node];
            node = (node << 1) | (isOne ? 1 : 0);
        }
        this->scores[context] += (exactChance > groupChance ? 1 : 0) - (exactChance < groupChance ? 1 : 0);
        return node - (1U << BITS);
    }

    void Reset()
    {
        std::ranges::for_each(this->exactTrees, &NBitTree<BITS>::Reset);
        std::ranges::for_each(this->groupTrees, &NBitTree<BITS>::Reset);
        this->scores.fill(0);
    }

private:
    std::array<NBitTree<BITS>, CONTEXT_COUNT> exactTrees;
    std::array<NBitTree<BITS>, (CONTEXT_COUNT >> GROUP_SHIFT)> groupTrees;
    std::array<qint32, CONTEXT_COUNT> scores{};
};

// Remembers the last two values.
class NRecentValues final
{
public:
    // Returns nullopt if the value is a new one, which the caller decodes and passes to Add.
    [[nodiscard]] std::optional<quint32> Decode(NAzoRange& range)
    {
        std::optional<quint32> value;
        if(this->isRecent.Decode(range))
        {
            if(this->index.Decode(range) != 0)
            {
                std::swap(this->values[0], this->values[1]);
            }
            value = this->values[0];
        }
        return value;
    }

    void Add(quint32 value)
    {
        this->values[1] = this->values[0];
        this->values[0] = value;
    }

    void Reset(quint32 firstValue)
    {
        this->values = { firstValue, firstValue + 1 };
        this->isRecent.Reset();
        this->index.Reset();
    }

private:
    std::array<quint32, 2> values{};
    NBitState isRecent;
    NBitTree<1> index;
};

struct NMatch
{
    quint32 position = 0;
    quint32 length = 0;
};

}

struct NAzoDecoder::NModel
{
    static constexpr size_t BYTE_VALUES = size_t{ 1 } << BYTE_BITS;

    NBitState isMatch;
    NPredictor<BYTE_BITS, BYTE_VALUES, 5> bytes;
    NBitState isKnownMatch; // a match that was used before
    std::array<NMatch, CODE_COUNT> knownMatches;
    NRecentValues recentIndexes;
    NBitTree<CODE_BITS> indexes;
    NRecentValues recentDistances;
    NBitTree<CODE_BITS> distances;
    NPredictor<CODE_BITS, CODE_COUNT, 4> lengths;

    void Reset()
    {
        this->isMatch.Reset();
        this->bytes.Reset();
        this->isKnownMatch.Reset();
        for(quint32 index = 0; index < CODE_COUNT; index++)
        {
            this->knownMatches[index] = { 0, index + 2 };
        }
        this->recentIndexes.Reset(0);
        this->indexes.Reset();
        this->recentDistances.Reset(1);
        this->distances.Reset();
        this->lengths.Reset();
    }

    // Returns a match whose data starts at position in the block.
    [[nodiscard]] NMatch DecodeMatch(NAzoRange& range, quint32 currentPos)
    {
        NMatch match;
        size_t moved = CODE_COUNT - 1; // the entries before this one move back
        if(this->isKnownMatch.Decode(range))
        {
            std::optional<quint32> index = this->recentIndexes.Decode(range);
            if(!index)
            {
                index = this->indexes.Decode(range);
                this->recentIndexes.Add(*index);
            }
            match = this->knownMatches[*index];
            moved = *index;
        }
        else
        {
            std::optional<quint32> distance = this->recentDistances.Decode(range);
            if(!distance)
            {
                const auto& item = NDistanceTable::ITEMS[this->distances.Decode(range)];
                distance = item.base + range.DecodeNumber(item.extraBits);
                this->recentDistances.Add(*distance);
            }
            const auto& item = NLengthTable::ITEMS[this->lengths.Decode(range, NDistanceTable::GetCode(*distance))];
            match.length = item.base + range.DecodeNumber(item.extraBits);
            // The list keeps where the match was used, not where its data comes from.
            std::copy_backward(this->knownMatches.begin(), this->knownMatches.end() - 1, this->knownMatches.end());
            this->knownMatches[0] = { currentPos, match.length };
            if(*distance > currentPos)
            {
                ThrowDamaged();
            }
            match.position = currentPos - *distance;
            return match;
        }
        const auto begin = this->knownMatches.begin();
        std::copy_backward(begin, begin + static_cast<ptrdiff_t>(moved), begin + static_cast<ptrdiff_t>(moved) + 1);
        this->knownMatches[0] = match;
        return match;
    }
};

NAzoDecoder::NAzoDecoder(NInputPtr input)
    : input(std::move(input))
    , model(std::make_unique<NModel>())
{
}

NAzoDecoder::~NAzoDecoder() = default;

size_t NAzoDecoder::Read(quint8* out, size_t size)
{
    size_t count = 0;
    if(this->readPos < this->output.size() || DecodeNext())
    {
        count = std::min(size, this->output.size() - this->readPos);
        std::memcpy(out, this->output.data() + this->readPos, count);
        this->readPos += count;
    }
    return count;
}

bool NAzoDecoder::DecodeNext()
{
    if(!this->isStarted)
    {
        if(this->input->ReadU8() != VERSION)
        {
            ThrowUnsupported(QStringLiteral("AZO"));
        }
        this->input->Skip(1);
        this->isStarted = true;
    }
    this->output.clear();
    this->readPos = 0;
    if(this->input->IsAtEnd())
    {
        return false;
    }
    const quint32 size = this->input->ReadBe32();
    const quint32 packedSize = this->input->ReadBe32();
    const quint32 check = this->input->ReadBe32();
    if(size < packedSize || (size ^ packedSize) != check)
    {
        ThrowDamaged();
    }
    if(size == 0 || packedSize == 0)
    {
        return false;
    }
    if(size > MAX_BLOCK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray packed = this->input->ReadBytes(packedSize);
    this->output.resize(size);
    if(size == packedSize)
    {
        std::memcpy(this->output.data(), packed.constData(), size);
    }
    else if(size < packedSize + MIN_SAVING)
    {
        ThrowDamaged();
    }
    else
    {
        DecodeBlock(packed);
    }
    return true;
}

void NAzoDecoder::DecodeBlock(const QByteArray& packed)
{
    NAzoRange range(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    this->model->Reset();
    quint8* data = this->output.data();
    const quint32 size = static_cast<quint32>(this->output.size());
    data[0] = static_cast<quint8>(this->model->bytes.Decode(range, 0));
    quint32 pos = 1;
    while(pos < size)
    {
        if(!this->model->isMatch.Decode(range))
        {
            data[pos] = static_cast<quint8>(this->model->bytes.Decode(range, data[pos - 1]));
            pos++;
            continue;
        }
        const NMatch match = this->model->DecodeMatch(range, pos);
        if(match.position >= pos || match.length > size - pos)
        {
            ThrowDamaged();
        }
        const quint8* from = data + match.position;
        for(quint32 index = 0; index < match.length; index++)
        {
            data[pos + index] = from[index];
        }
        pos += match.length;
    }
}

}
