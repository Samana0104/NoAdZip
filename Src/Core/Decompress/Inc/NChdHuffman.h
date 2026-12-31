#pragma once

#include "NMsbBitReader.h"

namespace NoAdZip
{

// The Huffman codes in CHD disc images. The longest codes come first, which is the other way round than usual.
class NChdHuffman final
{
public:
    // maxBits: of a code
    NChdHuffman(size_t symbolCount, unsigned maxBits);

    // The lengths of the codes come in one of two forms. These throw DAMAGED.
    void ReadShortTable(NMsbBitReader& bits);
    void ReadLongTable(NMsbBitReader& bits);
    [[nodiscard]] quint32 Read(NMsbBitReader& bits) const;

    // Data that is only packed with these codes, one for each byte
    [[nodiscard]] static std::vector<quint8> Unpack(const NInputPtr& input, size_t size);

private:
    struct NCode
    {
        quint16 symbol = 0;
        quint8 size = 0; // 0 for bits that are not a code
    };

    void MakeTable();

    std::vector<quint8> sizes;
    unsigned maxBits;
    std::vector<NCode> table; // by the next maxBits bits
};

}
