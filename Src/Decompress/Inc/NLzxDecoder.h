#pragma once

#include "NHuffmanTable.h"
#include "NLzxBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

struct NLzxStyle
{
    unsigned windowBits = 15;
    // WIM images leave out the header, have a short form for the usual block size, and are not split into frames.
    bool isImage = false;
};

// The LZX data of cabinet and help files and of WIM images, before the addresses in x86 code are restored (see NLzxSource)
class NLzxDecoder final : public NWindowDecoder
{
public:
    static constexpr size_t FRAME_SIZE = 32 * 1024;

    // size: of the unpacked data. It must fit in the window for images.
    NLzxDecoder(NInputPtr input, const NLzxStyle& style, quint64 size);

    // Size of the x86 program, or 0 if no addresses were changed. Known after the first Read.
    [[nodiscard]] quint32 GetTranslationSize() const;

protected:
    void Decode() override;

private:
    static constexpr size_t BYTE_VALUES = 256;
    static constexpr size_t MAX_SLOTS = 50;
    static constexpr size_t MAX_MAIN_SYMBOLS = BYTE_VALUES + 8 * MAX_SLOTS;
    static constexpr size_t LENGTH_SYMBOLS = 249;
    static constexpr size_t ALIGNED_SYMBOLS = 8;
    static constexpr unsigned MAX_CODE_BITS = 16;

    enum class NBlockKind : quint32
    {
        NONE = 0,
        VERBATIM = 1,
        ALIGNED = 2,
        UNPACKED = 3
    };

    void ReadHeader();
    [[nodiscard]] size_t ReadBlockSize();
    void ReadBlockHeader();
    void ReadLengths(quint8* lengths, size_t count);
    void CopyUnpacked(size_t size);
    void DecodeSymbols(size_t size);

    NInputPtr input;
    NLzxBitReader bits;
    quint64 leftSize;
    NLzxStyle style;
    size_t slotCount;
    size_t frameLeft; // matches do not cross the end of a frame
    size_t blockLeft = 0;
    NBlockKind blockKind = NBlockKind::NONE;
    bool isOddBlock = false; // an unpacked block that is followed by one unused byte
    bool isStarted = false;
    quint32 translationSize = 0;
    std::array<quint32, 3> repeatOffsets{ 1, 1, 1 };
    std::array<quint8, MAX_MAIN_SYMBOLS> mainLengths{};
    std::array<quint8, LENGTH_SYMBOLS> lengthLengths{};
    NHuffmanTable<MAX_MAIN_SYMBOLS, 11, MAX_CODE_BITS> mainTable;
    NHuffmanTable<LENGTH_SYMBOLS, 10, MAX_CODE_BITS> lengthTable;
    NHuffmanTable<ALIGNED_SYMBOLS, 7, 7> alignedTable;
};

}
