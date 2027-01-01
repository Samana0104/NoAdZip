#pragma once

#include "NHuffmanTable.h"
#include "NRarDecoder.h"

namespace NoAdZip
{

// The method of RAR 5 to 7
class NRar5Decoder final : public NRarDecoder
{
public:
    // isLarge: the variant of RAR 7 for windows of more than 4 GB, with more distance codes
    NRar5Decoder(quint64 windowSize, bool isLarge);

protected:
    void OnFileStart() override;
    void DecodeUntil(size_t stopPos) override;
    void OnFileEnd() override;

private:
    static constexpr size_t CODE_SYMBOLS = 306;
    static constexpr size_t MAX_DISTANCE_SYMBOLS = 80;
    static constexpr size_t LOW_DISTANCE_SYMBOLS = 16;
    static constexpr size_t LENGTH_SYMBOLS = 44;
    static constexpr unsigned MAX_CODE_BITS = 15;

    void ReadBlockHeader();
    void ReadTables();
    void ReadFilter();
    [[nodiscard]] quint32 ReadFilterNumber();
    [[nodiscard]] size_t ReadLength(quint32 symbol);
    [[nodiscard]] size_t ReadDistance();

    size_t distanceSymbols;
    quint64 blockEnd = 0; // in bits
    bool isLastBlock = false;
    bool hasTables = false;
    std::array<size_t, 4> lastDistances{};
    size_t lastLength = 0;
    NHuffmanTable<CODE_SYMBOLS, 11, MAX_CODE_BITS> codeTable;
    NHuffmanTable<MAX_DISTANCE_SYMBOLS, 9, MAX_CODE_BITS> distanceTable;
    NHuffmanTable<LOW_DISTANCE_SYMBOLS, 8, MAX_CODE_BITS> lowDistanceTable;
    NHuffmanTable<LENGTH_SYMBOLS, 9, MAX_CODE_BITS> lengthTable;
};

}
