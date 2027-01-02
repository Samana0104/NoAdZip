#include "NByteHuffmanDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NByteHuffmanDecoder::NByteHuffmanDecoder(NInputPtr input, const quint64 size)
    : input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
{
    if(size > 0)
    {
        this->root = ReadNode(0);
    }
}

quint16 NByteHuffmanDecoder::ReadNode(const int depth)
{
    constexpr int MAX_DEPTH = 256;
    if(depth > MAX_DEPTH || this->nodes.size() > MAX_NODES)
    {
        ThrowDamaged();
    }
    if(this->bits.Read(1) != 0)
    {
        return static_cast<quint16>(IS_BYTE | this->bits.Read(8));
    }
    const size_t index = this->nodes.size();
    this->nodes.emplace_back();
    for(const size_t side : { 0, 1 })
    {
        const quint16 next = ReadNode(depth + 1);
        this->nodes[index].next[side] = next;
    }
    return static_cast<quint16>(index);
}

size_t NByteHuffmanDecoder::Read(quint8* out, const size_t size)
{
    const size_t count = static_cast<size_t>(std::min<quint64>(size, this->leftSize));
    for(quint8& byte : std::span(out, count))
    {
        quint16 node = this->root;
        while((node & IS_BYTE) == 0)
        {
            node = this->nodes[node].next[this->bits.Read(1)];
        }
        byte = static_cast<quint8>(node);
    }
    this->bits.CheckEnd();
    this->leftSize -= count;
    return count;
}

}
