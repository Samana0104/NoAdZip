#include "NStormBlock.h"

#include "NArchiveError.h"
#include "NLsbBitReader.h"
#include "NLsbHuffmanTable.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

// The tables and the ways to use them were taken from StormLib (see Licenses/THIRD_PARTY_NOTICES.txt).

// How often each byte comes in the kinds of data that the Huffman codes start with. The rest of each table is 0.
constexpr std::array<std::array<quint8, 256>, 9> START_WEIGHTS{ { { { 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 } },
                                                                  { { 84, 22, 22, 13, 12, 8, 6, 5, 6, 5, 6, 3, 4, 4, 3, 5, 14, 11, 20, 19, 19, 9, 11, 6, 5, 4, 3, 2, 3, 2, 2, 2, 13, 7, 9, 6, 6, 4, 3, 2, 4, 3,
                                                                      3, 3, 3, 3, 2, 2, 9, 6, 4, 4, 4, 4, 3, 2, 3, 2, 2, 2, 2, 3, 2, 4, 8, 3, 4, 7, 9, 5, 3, 3, 3, 3, 2, 2, 2, 3, 2, 2, 3, 2, 2, 2, 2, 2, 2, 2,
                                                                      2, 1, 1, 1, 2, 1, 2, 2, 6, 10, 8, 8, 6, 7, 4, 3, 4, 4, 2, 2, 4, 2, 3, 3, 4, 3, 7, 7, 9, 6, 4, 3, 3, 2, 1, 2, 2, 2, 2, 2, 10, 2, 2, 3, 2, 2,
                                                                      1, 1, 2, 2, 2, 6, 3, 5, 2, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 3, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 2, 4, 4, 4, 7, 9, 8, 12, 2, 1, 1, 1, 1,
                                                                      1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 3, 4, 1, 2, 4, 5, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 4, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1,
                                                                      1, 1, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 2, 2, 2, 6, 75 } },
                                                                  { { 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 39, 0, 0, 35, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 6,
                                                                      14, 16, 4, 6, 8, 5, 4, 4, 3, 3, 2, 2, 3, 3, 1, 1, 2, 1, 1, 1, 4, 2, 4, 2, 2, 2, 1, 1, 4, 1, 1, 2, 3, 3, 2, 3, 1, 3, 6, 4, 1, 1, 1, 1, 1, 1,
                                                                      2, 1, 2, 1, 1, 1, 41, 7, 22, 18, 64, 10, 10, 17, 37, 1, 3, 23, 16, 38, 42, 16, 1, 35, 35, 47, 16, 6, 7, 2, 9, 1, 1, 1, 1, 1 } },
                                                                  { { 255, 11, 7, 5, 11, 2, 2, 2, 6, 2, 2, 1, 4, 2, 1, 3, 9, 1, 1, 1, 3, 4, 1, 1, 2, 1, 1, 1, 2, 1, 1, 1, 5, 1, 1, 1, 13, 1, 1, 1, 1, 1, 1, 1, 1,
                                                                      1, 1, 1, 2, 1, 1, 3, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 10, 4, 2, 1, 6, 3, 2, 1, 1, 1, 1, 1, 3, 1, 1, 1, 5, 2, 3, 4, 3, 3, 3, 2, 1, 1, 1,
                                                                      2, 1, 2, 3, 3, 1, 3, 1, 1, 2, 5, 1, 1, 4, 3, 5, 1, 3, 1, 3, 3, 2, 1, 4, 3, 10, 6, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 10, 2, 5, 1, 1, 2,
                                                                      7, 2, 23, 1, 5, 1, 1, 14, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                                      1, 1, 1, 1, 1, 1, 1, 1, 1, 6, 2, 1, 4, 5, 1, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                                      1, 1, 1, 7, 1, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 17 } },
                                                                  { { 255, 251, 152, 154, 132, 133, 99, 100, 62, 62, 34, 34, 19, 19, 24, 23 } },
                                                                  { { 255, 241, 157, 158, 154, 155, 154, 151, 147, 147, 140, 142, 134, 136, 128, 130, 124, 124, 114, 115, 105, 107, 95, 96, 85, 86, 74, 75, 64,
                                                                      65, 55, 55, 47, 47, 39, 39, 33, 33, 27, 28, 23, 23, 19, 19, 16, 16, 13, 13, 11, 11, 9, 9, 8, 8, 7, 7, 6, 5, 5, 4, 4, 4, 25, 24 } },
                                                                  { { 195, 203, 245, 65, 255, 123, 247, 33, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 191, 204, 242, 64, 253, 124, 247, 34, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 122,
                                                                      70 } },
                                                                  { { 195, 217, 239, 61, 249, 124, 233, 30, 253, 171, 241, 44, 252, 91, 254, 23, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 189, 217, 236, 61, 245, 125, 232, 29, 251, 174, 240, 44,
                                                                      251, 92, 255, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 112, 108 } },
                                                                  { { 186, 197, 218, 51, 227, 109, 216, 24, 229, 148, 218, 35, 223, 74, 209, 16, 238, 175, 228, 44, 234, 90, 222, 21, 244, 135, 233, 33, 246, 67,
                                                                      252, 18, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 176, 199, 216, 51, 227, 107, 214,
                                                                      24, 231, 149, 216, 35, 219, 73, 208, 17, 233, 178, 226, 43, 232, 92, 221, 21, 241, 135, 231, 32, 247, 68, 255, 19, 0, 0, 0, 0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 95, 158 } } } };

[[nodiscard]] NInputPtr OpenInput(std::span<const quint8> packed)
{
    const QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()));
    NInputPtr input = MakeInput(std::make_unique<NMemorySource>(data));
    return input;
}

// A Huffman tree whose nodes are sorted by weight, with the heaviest first. The two children of a node are neighbors.
class NAdaptiveTree final
{
public:
    static constexpr quint32 END = 0x100;
    static constexpr quint32 NEW_BYTE = 0x101;

    explicit NAdaptiveTree(const std::array<quint8, 256>& weights)
    {
        this->nodes[HEAD].next = HEAD;
        this->nodes[HEAD].previous = HEAD;
        quint32 maxWeight = 0;
        for(quint32 value = 0; value < weights.size(); value++)
        {
            if(weights[value] != 0)
            {
                this->leaves[value] = AddNode(value, weights[value], HEAD);
                maxWeight = Sort(this->leaves[value], maxWeight);
            }
        }
        this->leaves[END] = AddNode(END, 1, this->nodes[HEAD].previous);
        this->leaves[NEW_BYTE] = AddNode(NEW_BYTE, 1, this->nodes[HEAD].previous);
        size_t low = this->nodes[HEAD].previous;
        while(low != HEAD && this->nodes[low].previous != HEAD)
        {
            const size_t high = this->nodes[low].previous;
            const size_t parent = AddNode(0, this->nodes[high].weight + this->nodes[low].weight, HEAD);
            this->nodes[low].parent = parent;
            this->nodes[high].parent = parent;
            this->nodes[parent].child = low;
            maxWeight = Sort(parent, maxWeight);
            low = this->nodes[high].previous;
        }
    }

    [[nodiscard]] quint32 Decode(NLsbBitReader& bits) const
    {
        size_t node = this->nodes[HEAD].next;
        while(this->nodes[node].child != NONE)
        {
            const size_t low = this->nodes[node].child;
            node = bits.Read(1) != 0 ? this->nodes[low].previous : low;
        }
        return this->nodes[node].value;
    }

    // Splits the lightest node, to make room for a byte that did not come before.
    void AddByte(quint32 value)
    {
        const size_t last = this->nodes[HEAD].previous;
        const size_t high = AddNode(this->nodes[last].value, this->nodes[last].weight, last);
        this->nodes[high].parent = last;
        const size_t low = AddNode(value, 0, high);
        this->nodes[low].parent = last;
        this->nodes[last].child = low;
        this->leaves[this->nodes[last].value] = high;
        this->leaves[value] = low;
        AddWeight(value);
    }

    void AddWeight(quint32 value)
    {
        for(size_t node = this->leaves[value]; node != NONE; node = this->nodes[node].parent)
        {
            this->nodes[node].weight++;
            const size_t higher = FindHigher(this->nodes[node].previous, this->nodes[node].weight);
            const size_t other = this->nodes[higher].next;
            if(other != node)
            {
                Swap(node, higher, other);
            }
        }
    }

private:
    static constexpr size_t HEAD = 0;
    static constexpr size_t NONE = ~size_t{ 0 };
    static constexpr size_t MAX_NODES = 1 + 2 * 258;

    struct NNode
    {
        size_t next = NONE;
        size_t previous = NONE;
        size_t parent = NONE;
        size_t child = NONE; // the lighter one. The heavier one comes before it.
        quint32 value = 0;
        quint32 weight = 0;
    };

    [[nodiscard]] size_t AddNode(quint32 value, quint32 weight, size_t after)
    {
        if(this->nodeCount == MAX_NODES)
        {
            ThrowDamaged();
        }
        const size_t node = this->nodeCount;
        this->nodeCount++;
        this->nodes[node].value = value;
        this->nodes[node].weight = weight;
        Link(after, node);
        return node;
    }

    void Link(size_t after, size_t node)
    {
        const size_t next = this->nodes[after].next;
        this->nodes[node].next = next;
        this->nodes[node].previous = after;
        this->nodes[next].previous = node;
        this->nodes[after].next = node;
    }

    void Unlink(size_t node)
    {
        this->nodes[this->nodes[node].previous].next = this->nodes[node].next;
        this->nodes[this->nodes[node].next].previous = this->nodes[node].previous;
    }

    [[nodiscard]] size_t FindHigher(size_t node, quint32 weight) const
    {
        while(node != HEAD && this->nodes[node].weight < weight)
        {
            node = this->nodes[node].previous;
        }
        return node;
    }

    [[nodiscard]] quint32 Sort(size_t node, quint32 maxWeight)
    {
        const quint32 weight = this->nodes[node].weight;
        if(weight < maxWeight)
        {
            const size_t higher = FindHigher(this->nodes[HEAD].previous, weight);
            Unlink(node);
            Link(higher, node);
        }
        const quint32 larger = std::max(weight, maxWeight);
        return larger;
    }

    void Swap(size_t node, size_t higher, size_t other)
    {
        if(this->nodes[other].parent == NONE || this->nodes[node].parent == NONE)
        {
            ThrowDamaged();
        }
        Unlink(other);
        Link(node, other);
        Unlink(node);
        Link(higher, node);
        const size_t nodeParent = this->nodes[node].parent;
        const size_t otherParent = this->nodes[other].parent;
        const bool isOtherLow = this->nodes[otherParent].child == other;
        if(this->nodes[nodeParent].child == node)
        {
            this->nodes[nodeParent].child = other;
        }
        if(isOtherLow)
        {
            this->nodes[otherParent].child = node;
        }
        this->nodes[node].parent = otherParent;
        this->nodes[other].parent = nodeParent;
    }

    std::array<NNode, MAX_NODES> nodes{};
    std::vector<size_t> leaves = std::vector<size_t>(NEW_BYTE + 1, NONE);
    size_t nodeCount = 1;
};

}

NStormBlock::NBlock NStormBlock::Explode(std::span<const quint8> packed, size_t maxSize)
{
    constexpr quint32 MIN_DISTANCE_BITS = 4;
    constexpr quint32 MAX_DISTANCE_BITS = 6;
    constexpr size_t MIN_LENGTH = 2;
    constexpr size_t END_LENGTH = 519;
    constexpr quint32 SHORT_DISTANCE_BITS = 2;
    static constexpr std::array<quint8, 16> LENGTH_LENGTHS{ 3, 2, 3, 3, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 7, 7 };
    static constexpr std::array<quint16, 16> LENGTH_BASES{ 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264 };
    static constexpr std::array<quint8, 16> LENGTH_EXTRA_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 };
    // How many distance codes have each length
    static constexpr std::array<std::pair<quint8, quint8>, 6> DISTANCE_COUNTS{ { { 2, 1 }, { 4, 2 }, { 5, 4 }, { 6, 15 }, { 7, 26 }, { 8, 16 } } };
    static constexpr std::array<quint8, 256> LITERAL_LENGTHS{
        11, 12, 12, 12, 12, 12, 12, 12, 12, 8, 7, 12, 12, 7, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 13, 12, 12, 12, 12, 12, 4, 10, 8, 12,
        10, 12, 10, 8, 7, 7, 8, 9, 7, 6, 7, 8, 7, 6, 7, 7, 7, 7, 8, 7, 7, 8, 8, 12, 11, 7, 9, 11, 12, 6, 7, 6, 6, 5, 7, 8, 8, 6, 11, 9, 6, 7, 6, 6,
        7, 11, 6, 6, 6, 7, 9, 8, 9, 9, 11, 8, 11, 9, 12, 8, 12, 5, 6, 6, 6, 5, 6, 6, 6, 5, 11, 7, 5, 6, 5, 5, 6, 10, 5, 5, 5, 5, 8, 7, 8, 8, 10,
        11, 11, 12, 12, 12, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
        13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
        12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 13, 12, 13, 13,
        13, 12, 13, 13, 13, 12, 13, 13, 13, 13, 12, 13, 13, 13, 12, 12, 12, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13
    };
    const NInputPtr input = OpenInput(packed);
    const quint8 literalKind = input->ReadU8();
    const quint8 distanceBits = input->ReadU8();
    if(literalKind > 1 || distanceBits < MIN_DISTANCE_BITS || distanceBits > MAX_DISTANCE_BITS)
    {
        ThrowDamaged();
    }
    std::vector<quint8> distanceLengths;
    for(const auto& [length, count] : DISTANCE_COUNTS)
    {
        distanceLengths.insert(distanceLengths.end(), count, length);
    }
    NLsbHuffmanTable lengthTable;
    NLsbHuffmanTable distanceTable;
    NLsbHuffmanTable literalTable;
    lengthTable.Build(LENGTH_LENGTHS, true);
    distanceTable.Build(distanceLengths, true);
    if(literalKind == 1)
    {
        literalTable.Build(LITERAL_LENGTHS, true);
    }
    NLsbBitReader bits(*input);
    NBlock out;
    while(true)
    {
        bits.Fill();
        if(bits.Take(1) == 0)
        {
            const quint32 value = literalKind == 1 ? literalTable.Decode(bits) : bits.Take(8);
            if(out.size() >= maxSize)
            {
                ThrowDamaged();
            }
            out.push_back(static_cast<quint8>(value));
            continue;
        }
        const quint32 code = lengthTable.Decode(bits);
        const size_t length = LENGTH_BASES[code] + bits.Take(LENGTH_EXTRA_BITS[code]);
        if(length == END_LENGTH)
        {
            break;
        }
        const quint32 lowBits = length == MIN_LENGTH ? SHORT_DISTANCE_BITS : distanceBits;
        const quint32 highPart = distanceTable.Decode(bits);
        const size_t distance = ((static_cast<size_t>(highPart) << lowBits) | bits.Take(lowBits)) + 1;
        if(distance > out.size() || length > maxSize - out.size())
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < length; index++)
        {
            out.push_back(out[out.size() - distance]);
        }
    }
    bits.CheckEnd();
    return out;
}

NStormBlock::NBlock NStormBlock::UnpackHuffman(std::span<const quint8> packed, size_t maxSize)
{
    constexpr quint8 KIND_MASK = 0x0F;
    const NInputPtr input = OpenInput(packed);
    const quint8 kind = input->ReadU8() & KIND_MASK;
    if(kind >= START_WEIGHTS.size())
    {
        ThrowDamaged();
    }
    const auto tree = std::make_unique<NAdaptiveTree>(START_WEIGHTS[kind]);
    NLsbBitReader bits(*input);
    NBlock out;
    while(out.size() < maxSize)
    {
        quint32 value = tree->Decode(bits);
        bits.CheckEnd();
        if(value == NAdaptiveTree::END)
        {
            break;
        }
        if(value == NAdaptiveTree::NEW_BYTE)
        {
            value = bits.Read(8);
            tree->AddByte(value);
            if(kind != 0)
            {
                tree->AddWeight(value);
            }
        }
        out.push_back(static_cast<quint8>(value));
        if(kind == 0)
        {
            tree->AddWeight(value);
        }
    }
    return out;
}

NStormBlock::NBlock NStormBlock::UnpackSound(std::span<const quint8> packed, size_t channelCount, size_t maxSize)
{
    constexpr size_t MAX_CHANNELS = 2;
    constexpr int START_STEP = 0x2C;
    constexpr int MAX_STEP = 88;
    constexpr int JUMP = 8;
    constexpr quint8 REPEAT = 0x80;
    constexpr quint8 JUMP_CODE = 0x81;
    constexpr quint8 IS_NEGATIVE = 0x40;
    constexpr quint8 STEP_MASK = 0x1F;
    constexpr int VALUE_BITS = 6;
    static constexpr std::array<int, 32> NEXT_STEPS{ -1, 0, -1, 4, -1, 2, -1, 6, -1, 1, -1, 5, -1, 3, -1, 7, -1, 1, -1, 5, -1, 3, -1, 7, -1, 2, -1, 4, -1, 6, -1, 8 };
    static constexpr std::array<int, MAX_STEP + 1> STEP_SIZES{
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
        337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
        5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    const size_t headerSize = 2 + channelCount * sizeof(qint16);
    if(channelCount == 0 || channelCount > MAX_CHANNELS || packed.size() < headerSize)
    {
        ThrowDamaged();
    }
    NBlock out;
    const auto write = [&out, maxSize](int sample)
    {
        if(maxSize - out.size() < sizeof(qint16))
        {
            ThrowDamaged();
        }
        out.push_back(static_cast<quint8>(sample));
        out.push_back(static_cast<quint8>(sample >> 8));
    };
    const int shift = packed[1];
    std::array<int, MAX_CHANNELS> samples{};
    std::array<int, MAX_CHANNELS> steps{ START_STEP, START_STEP };
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        samples[channel] = static_cast<qint16>(packed[2 + channel * 2] | (packed[3 + channel * 2] << 8));
        write(samples[channel]);
    }
    size_t channel = channelCount - 1;
    for(const quint8 code : packed.subspan(headerSize))
    {
        channel = (channel + 1) % channelCount;
        int& step = steps[channel];
        if(code == REPEAT)
        {
            step = std::max(step - 1, 0);
            write(samples[channel]);
        }
        else if(code == JUMP_CODE)
        {
            step = std::min(step + JUMP, MAX_STEP);
            channel = (channel + 1) % channelCount; // the next code is for the same channel
        }
        else
        {
            const int stepSize = STEP_SIZES[static_cast<size_t>(step)];
            int difference = shift < 32 ? stepSize >> shift : 0;
            for(int bit = 0; bit < VALUE_BITS; bit++)
            {
                difference += (code & (1 << bit)) ? stepSize >> bit : 0;
            }
            const int sample = samples[channel] + ((code & IS_NEGATIVE) ? -difference : difference);
            samples[channel] = std::clamp<int>(sample, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
            write(samples[channel]);
            step = std::clamp(step + NEXT_STEPS[code & STEP_MASK], 0, MAX_STEP);
        }
    }
    return out;
}

NStormBlock::NBlock NStormBlock::UnpackSparse(std::span<const quint8> packed, size_t maxSize)
{
    constexpr size_t HEADER_SIZE = 4;
    constexpr quint8 HAS_DATA = 0x80;
    constexpr quint8 COUNT_MASK = 0x7F;
    constexpr size_t MIN_ZEROS = 3;
    if(packed.size() < HEADER_SIZE)
    {
        ThrowDamaged();
    }
    const size_t size = (static_cast<size_t>(packed[0]) << 24) | (static_cast<size_t>(packed[1]) << 16) | (static_cast<size_t>(packed[2]) << 8) | packed[3];
    if(size > maxSize)
    {
        ThrowDamaged();
    }
    NBlock out;
    size_t position = HEADER_SIZE;
    while(position < packed.size() && out.size() < size)
    {
        const quint8 code = packed[position];
        position++;
        if(code & HAS_DATA)
        {
            const size_t count = std::min(static_cast<size_t>(code & COUNT_MASK) + 1, size - out.size());
            if(count > packed.size() - position)
            {
                ThrowDamaged();
            }
            out.insert(out.end(), packed.begin() + static_cast<ptrdiff_t>(position), packed.begin() + static_cast<ptrdiff_t>(position + count));
            position += count;
        }
        else
        {
            out.resize(out.size() + std::min(static_cast<size_t>(code & COUNT_MASK) + MIN_ZEROS, size - out.size()));
        }
    }
    return out;
}

}
