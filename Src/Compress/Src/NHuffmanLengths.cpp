#include "NHuffmanLengths.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_LENGTH = 32;

}

void NHuffmanLengths::Make(std::span<const quint32> counts, unsigned maxBits, std::span<quint8> lengths)
{
    std::fill(lengths.begin(), lengths.end(), quint8{ 0 });

    // The count in the high bits, the symbol in the low bits
    std::array<quint64, MAX_SYMBOLS> sorted;
    size_t usedCount = 0;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        if(counts[symbol] > 0)
        {
            sorted[usedCount++] = (static_cast<quint64>(counts[symbol]) << 32) | symbol;
        }
    }
    if(usedCount <= 2)
    {
        for(size_t index = 0; index < usedCount; index++)
        {
            lengths[sorted[index] & 0xFFFFFFFF] = 1;
        }
        return;
    }
    std::sort(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(usedCount));

    // Join the two rarest nodes until one is left. New nodes appear in rising order, so two queues are enough.
    std::array<quint64, MAX_SYMBOLS * 2> weights;
    std::array<quint16, MAX_SYMBOLS * 2> parents{};
    for(size_t index = 0; index < usedCount; index++)
    {
        weights[index] = sorted[index] >> 32;
    }
    size_t leaf = 0;
    size_t inner = usedCount;
    const size_t nodeCount = usedCount * 2 - 1;
    for(size_t node = usedCount; node < nodeCount; node++)
    {
        quint64 weight = 0;
        for(int child = 0; child < 2; child++)
        {
            const bool isLeaf = leaf < usedCount && (inner >= node || weights[leaf] <= weights[inner]);
            size_t& next = isLeaf ? leaf : inner;
            weight += weights[next];
            parents[next] = static_cast<quint16>(node);
            next++;
        }
        weights[node] = weight;
    }

    // Count the codes of each length. Codes that are too long are cut.
    std::array<quint16, MAX_SYMBOLS * 2> depths{};
    std::array<quint32, MAX_LENGTH + 1> lengthCounts{};
    for(size_t node = nodeCount - 1; node-- > 0;)
    {
        depths[node] = static_cast<quint16>(depths[parents[node]] + 1);
        if(node < usedCount)
        {
            lengthCounts[std::min<unsigned>(depths[node], maxBits)]++;
        }
    }
    // After cutting, the codes need more room than there is. Make other codes longer until they fit.
    quint64 room = 0;
    for(unsigned length = 1; length <= maxBits; length++)
    {
        room += static_cast<quint64>(lengthCounts[length]) << (maxBits - length);
    }
    const quint64 maxRoom = 1ULL << maxBits;
    while(room > maxRoom)
    {
        // Put one of the longest codes next to the deepest code that is shorter.
        unsigned length = maxBits - 1;
        while(lengthCounts[length] == 0)
        {
            length--;
        }
        lengthCounts[length]--;
        lengthCounts[length + 1] += 2;
        lengthCounts[maxBits]--;
        room--;
    }

    // The rarest symbols get the longest codes.
    size_t index = 0;
    for(unsigned length = maxBits; length > 0; length--)
    {
        for(quint32 count = lengthCounts[length]; count > 0; count--)
        {
            lengths[sorted[index++] & 0xFFFFFFFF] = static_cast<quint8>(length);
        }
    }
}

void NHuffmanLengths::MakeCodes(std::span<const quint8> lengths, std::span<quint32> codes)
{
    std::array<quint32, MAX_LENGTH + 1> counts{};
    for(const quint8 length : lengths)
    {
        counts[length]++;
    }
    counts[0] = 0;
    std::array<quint32, MAX_LENGTH + 1> next{};
    for(unsigned length = 1; length <= MAX_LENGTH; length++)
    {
        next[length] = (next[length - 1] + counts[length - 1]) << 1;
    }
    for(size_t symbol = 0; symbol < lengths.size(); symbol++)
    {
        codes[symbol] = lengths[symbol] > 0 ? next[lengths[symbol]]++ : 0;
    }
}

void NHuffmanLengths::MakeReversedCodes(std::span<const quint8> lengths, std::span<quint32> codes)
{
    MakeCodes(lengths, codes);
    for(size_t symbol = 0; symbol < lengths.size(); symbol++)
    {
        quint32 reversed = 0;
        for(unsigned bit = 0; bit < lengths[symbol]; bit++)
        {
            reversed = (reversed << 1) | ((codes[symbol] >> bit) & 1);
        }
        codes[symbol] = reversed;
    }
}

}
