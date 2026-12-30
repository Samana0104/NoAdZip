#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A decoding table of Zstandard's FSE codes
struct NFseTable
{
    static constexpr unsigned MAX_BITS = 9;

    struct NEntry
    {
        quint16 nextBase;
        quint8 symbol;
        quint8 bitCount;
    };

    // Reads the probabilities. Returns the end of their data. 8 more bytes must be readable.
    [[nodiscard]] const quint8* Read(unsigned maxBits, size_t maxSymbols, const quint8* data, const quint8* dataEnd);
    void Build(unsigned newBits, std::span<const qint16> counts);

    std::array<NEntry, size_t{ 1 } << MAX_BITS> entries;
    unsigned bits = 0;

private:
    static constexpr size_t MAX_SYMBOLS = 256;
};

}
