#pragma once

#include "NHuffmanTable.h"
#include "NPpmd7Model.h"
#include "NPpmdCarrylessRange.h"
#include "NRarDecoder.h"

namespace NoAdZip
{

// The method of RAR 3 and 4: matches with Huffman codes, or PPMd for text
class NRar3Decoder final : public NRarDecoder
{
public:
    explicit NRar3Decoder(quint64 windowSize);

protected:
    void OnFileStart() override;
    void DecodeUntil(size_t stopPos) override;
    void OnFileEnd() override;

private:
    static constexpr size_t CODE_SYMBOLS = 299;
    static constexpr size_t DISTANCE_SYMBOLS = 60;
    static constexpr size_t LOW_DISTANCE_SYMBOLS = 17;
    static constexpr size_t LENGTH_SYMBOLS = 28;
    static constexpr size_t TOTAL_SYMBOLS = CODE_SYMBOLS + DISTANCE_SYMBOLS + LOW_DISTANCE_SYMBOLS + LENGTH_SYMBOLS;
    static constexpr unsigned MAX_CODE_BITS = 15;
    static constexpr int DEFAULT_ESCAPE = 2;

    // A filter is a program for a virtual machine. Real archives only have the programs that come with RAR,
    // so this knows them by their checksum and does not run them.
    struct NProgram
    {
        std::optional<NRarFilterKind> kind; // empty for unknown ones
        quint32 blockSize = 0;              // of the last use
    };

    void ReadBlockStart();
    void ReadTables();
    void StartPpmd();
    // Returns false at the end of the file.
    [[nodiscard]] bool ReadBlockEnd();
    // Both return false at the end of the file.
    [[nodiscard]] bool DecodeSymbol();
    [[nodiscard]] bool DecodePpmdSymbol();
    [[nodiscard]] quint8 ReadPpmdByte();
    [[nodiscard]] size_t ReadDistance();
    void PushDistance(size_t distance);
    // Reads the description of a filter. readByte returns its next byte.
    void ReadFilter(const std::function<quint8()>& readByte);
    void ParseFilter(quint8 flags, const std::vector<quint8>& data);

    bool isPpmd = false;
    bool hasTables = false;
    bool isFileEnd = false; // the data says that the file is complete
    std::array<quint8, TOTAL_SYMBOLS> lengths{};
    std::array<size_t, 4> lastDistances{};
    size_t lastLength = 0;
    quint32 lastLowDistance = 0;
    unsigned lowDistanceRepeats = 0;
    NHuffmanTable<CODE_SYMBOLS, 11, MAX_CODE_BITS> codeTable;
    NHuffmanTable<DISTANCE_SYMBOLS, 9, MAX_CODE_BITS> distanceTable;
    NHuffmanTable<LOW_DISTANCE_SYMBOLS, 8, MAX_CODE_BITS> lowDistanceTable;
    NHuffmanTable<LENGTH_SYMBOLS, 9, MAX_CODE_BITS> lengthTable;

    NPpmd7Model model;
    std::optional<NPpmdCarrylessRange> range;
    int escape = DEFAULT_ESCAPE;

    std::vector<NProgram> programs;
    size_t lastProgram = 0;
};

}
