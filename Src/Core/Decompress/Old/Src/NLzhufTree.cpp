#include "NLzhufTree.h"

namespace NoAdZip
{

NLzhufTree::NLzhufTree()
{
    for(size_t node = 0; node < SYMBOL_COUNT; node++)
    {
        this->frequencies[node] = 1;
        SetChild(node, static_cast<quint16>(NODE_COUNT + node));
    }
    size_t child = 0;
    for(size_t node = SYMBOL_COUNT; node < NODE_COUNT; node++)
    {
        this->frequencies[node] = this->frequencies[child] + this->frequencies[child + 1];
        SetChild(node, static_cast<quint16>(child));
        child += 2;
    }
    this->frequencies[NODE_COUNT] = std::numeric_limits<quint32>::max();
}

void NLzhufTree::BuildOffsets(NOffsetTable& table)
{
    std::array<quint8, OFFSET_SYMBOLS> lengths{};
    constexpr std::array<size_t, 6> LENGTH_ENDS{ 1, 4, 12, 24, 48, 64 }; // codes with 3, 4, 5... bits
    size_t symbol = 0;
    for(size_t index = 0; index < LENGTH_ENDS.size(); index++)
    {
        while(symbol < LENGTH_ENDS[index])
        {
            lengths[symbol++] = static_cast<quint8>(index + 3);
        }
    }
    table.Build(lengths.data(), lengths.size());
}

void NLzhufTree::SetChild(const size_t node, const quint16 child)
{
    this->children[node] = child;
    this->parents[child] = static_cast<quint16>(node);
    if(child < NODE_COUNT)
    {
        this->parents[child + 1U] = static_cast<quint16>(node);
    }
}

void NLzhufTree::Rebuild()
{
    size_t leafCount = 0;
    for(size_t node = 0; node < NODE_COUNT; node++)
    {
        if(this->children[node] >= NODE_COUNT)
        {
            this->frequencies[leafCount] = (this->frequencies[node] + 1) / 2;
            this->children[leafCount] = this->children[node];
            leafCount++;
        }
    }
    size_t child = 0;
    for(size_t end = SYMBOL_COUNT; end < NODE_COUNT; end++)
    {
        const quint32 frequency = this->frequencies[child] + this->frequencies[child + 1];
        size_t position = end;
        while(frequency < this->frequencies[position - 1])
        {
            position--;
        }
        std::copy_backward(this->frequencies.begin() + position, this->frequencies.begin() + end, this->frequencies.begin() + end + 1);
        std::copy_backward(this->children.begin() + position, this->children.begin() + end, this->children.begin() + end + 1);
        this->frequencies[position] = frequency;
        this->children[position] = static_cast<quint16>(child);
        child += 2;
    }
    for(size_t node = 0; node < NODE_COUNT; node++)
    {
        SetChild(node, this->children[node]);
    }
}

void NLzhufTree::Update(const quint32 symbol)
{
    constexpr quint32 MAX_FREQUENCY = 0x8000;
    if(this->frequencies[ROOT] == MAX_FREQUENCY)
    {
        Rebuild();
    }
    size_t node = this->parents[NODE_COUNT + symbol];
    while(true)
    {
        this->frequencies[node]++;
        const quint32 frequency = this->frequencies[node];
        if(frequency > this->frequencies[node + 1])
        {
            // Swap with the last node that is now less frequent.
            size_t other = node + 1;
            while(frequency > this->frequencies[other + 1])
            {
                other++;
            }
            std::swap(this->frequencies[node], this->frequencies[other]);
            const quint16 child = this->children[node];
            SetChild(node, this->children[other]);
            SetChild(other, child);
            node = other;
        }
        if(node == ROOT)
        {
            break;
        }
        node = this->parents[node];
    }
}

quint32 NLzhufTree::DecodeSymbol(NMsbBitReader& bits)
{
    size_t node = this->children[ROOT];
    while(node < NODE_COUNT)
    {
        node = this->children[node + bits.Read(1)];
    }
    const quint32 symbol = static_cast<quint32>(node - NODE_COUNT);
    Update(symbol);
    return symbol;
}

}
