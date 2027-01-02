#pragma once

#include "NMsbBitReader.h"

namespace NoAdZip
{

// A Huffman code for single bytes, with the tree at the start (StuffIt 3)
class NByteHuffmanDecoder final : public NByteSource
{
public:
    // size: of the unpacked data
    NByteHuffmanDecoder(NInputPtr input, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr quint16 IS_BYTE = 0x8000;
    static constexpr size_t MAX_NODES = 511;

    struct NNode
    {
        std::array<quint16, 2> next{}; // a node, or IS_BYTE and the byte
    };

    [[nodiscard]] quint16 ReadNode(int depth);

    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
    quint16 root = 0;
    std::vector<NNode> nodes;
};

}
