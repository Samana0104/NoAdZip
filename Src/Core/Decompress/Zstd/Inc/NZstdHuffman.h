#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The Huffman table for the literals of a Zstandard block
class NZstdHuffman final
{
public:
    static constexpr size_t PADDING = 8; // readable bytes that are needed before and after the data

    // Reads the code lengths. Returns the end of their data.
    [[nodiscard]] const quint8* Read(const quint8* data, const quint8* dataEnd);
    // One stream of literals
    void Decode(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const;
    // Four streams with their sizes in front
    void DecodeFour(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const;

private:
    static constexpr unsigned MAX_BITS = 11;
    static constexpr size_t MAX_SYMBOLS = 256;

    struct NEntry
    {
        quint8 symbol;
        quint8 bitCount;
    };

    [[nodiscard]] static size_t ReadWeights(const quint8* data, const quint8* dataEnd, std::span<quint8> weights);

    std::array<NEntry, size_t{ 1 } << MAX_BITS> table;
    unsigned tableBits = 0;
};

}
