#include "NLzmsCode.h"

namespace NoAdZip
{

void NLzmsCodeLengths::Build(std::span<const quint32> frequencies, std::span<quint8> lengths)
{
    struct NNode
    {
        quint64 frequency = 0;
        size_t parent = 0;
        unsigned depth = 0;
    };

    const size_t count = frequencies.size();
    if(count < 2)
    {
        std::ranges::fill(lengths, quint8{ 1 });
        return;
    }
    std::vector<quint16> order(count);
    std::iota(order.begin(), order.end(), quint16{ 0 });
    std::ranges::stable_sort(order, {}, [frequencies](quint16 symbol)
                             {
                                 return frequencies[symbol];
                             });

    // The leaves come first, then the inner nodes. Both parts are sorted by frequency, so the two rarest nodes are
    // always at one of the two starts.
    std::vector<NNode> nodes(2 * count - 1);
    for(size_t index = 0; index < count; index++)
    {
        nodes[index].frequency = frequencies[order[index]];
    }
    size_t nextLeaf = 0;
    size_t nextInner = count;
    for(size_t made = count; made < nodes.size(); made++)
    {
        for(int child = 0; child < 2; child++)
        {
            const bool isLeaf = nextLeaf < count && (nextInner == made || nodes[nextLeaf].frequency <= nodes[nextInner].frequency);
            const size_t rarest = isLeaf ? nextLeaf++ : nextInner++;
            nodes[made].frequency += nodes[rarest].frequency;
            nodes[rarest].parent = made;
        }
    }

    // Count the codes of each length, from the root down. An inner node replaces one code with two that are longer.
    std::array<size_t, MAX_LENGTH + 1> lengthCounts{};
    lengthCounts[1] = 2;
    for(size_t index = nodes.size() - 1; index-- > count;)
    {
        NNode& node = nodes[index];
        node.depth = nodes[node.parent].depth + 1;
        unsigned length = std::min(node.depth, MAX_LENGTH);
        if(length == MAX_LENGTH)
        {
            do
            {
                length--;
            } while(lengthCounts[length] == 0);
        }
        lengthCounts[length]--;
        lengthCounts[length + 1] += 2;
    }

    // The rarest symbols get the longest codes.
    size_t index = 0;
    for(unsigned length = MAX_LENGTH; length > 0; length--)
    {
        for(size_t number = 0; number < lengthCounts[length]; number++)
        {
            lengths[order[index]] = static_cast<quint8>(length);
            index++;
        }
    }
}

}
