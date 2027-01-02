#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Chooses the lengths of Huffman codes for an encoder.
class NHuffmanLengths final
{
public:
    NHuffmanLengths() = delete;

    static constexpr size_t MAX_SYMBOLS = 704;

    // Symbols that never appear get length 0. A single used symbol gets length 1.
    // The code is optimal if no length has to be cut to maxBits.
    static void Make(std::span<const quint32> counts, unsigned maxBits, std::span<quint8> lengths);

    // The codes in the usual order: shorter codes first, equal lengths by symbol.
    static void MakeCodes(std::span<const quint8> lengths, std::span<quint32> codes);
    // The same with reversed bits, for formats that store codes from the lowest bit.
    static void MakeReversedCodes(std::span<const quint8> lengths, std::span<quint32> codes);
};

}
