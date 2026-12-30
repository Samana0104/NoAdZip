#pragma once

#include "NInputBuffer.h"
#include "NWindowDecoder.h"
#include "NXxHash.h"

namespace NoAdZip
{

// Zstandard frames (RFC 8878), without dictionaries. Joined frames are supported.
class NZstdDecoder final : public NWindowDecoder
{
public:
    static constexpr quint32 MAGIC = 0xFD2FB528;

    explicit NZstdDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    static constexpr size_t MAX_BLOCK_SIZE = 128 * 1024;
    static constexpr size_t PADDING = 32; // copies and bit readers may touch this many bytes around the data
    static constexpr unsigned MAX_HUFFMAN_BITS = 11;
    static constexpr unsigned MAX_FSE_BITS = 9;
    static constexpr size_t MAX_HUFFMAN_SYMBOLS = 256;

    // Reads bits from the end of the data to the start.
    class NReverseBits;

    struct NFseEntry
    {
        quint16 nextBase;
        quint8 symbol;
        quint8 bitCount;
    };
    struct NFseTable
    {
        std::array<NFseEntry, size_t{ 1 } << MAX_FSE_BITS> entries;
        unsigned bits = 0;
        bool isValid = false; // a later block can use the table again
    };
    struct NHuffmanEntry
    {
        quint8 symbol;
        quint8 bitCount;
    };
    enum class NSequenceKind
    {
        LITERAL_LENGTH,
        OFFSET,
        MATCH_LENGTH
    };

    void ReadFrameHeader();
    void FinishFrame();
    void DecodeBlock(const quint8* data, const quint8* dataEnd);
    [[nodiscard]] const quint8* ReadLiterals(const quint8* data, const quint8* dataEnd);
    [[nodiscard]] const quint8* ReadHuffmanTable(const quint8* data, const quint8* dataEnd);
    [[nodiscard]] size_t ReadWeights(const quint8* data, const quint8* dataEnd, std::span<quint8> weights);
    void DecodeHuffman(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const;
    void DecodeFourHuffman(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const;
    [[nodiscard]] static const quint8* ReadFseTable(NFseTable& table, unsigned maxBits, size_t maxSymbols, const quint8* data, const quint8* dataEnd);
    static void BuildFseTable(NFseTable& table, unsigned bits, std::span<const qint16> counts);
    [[nodiscard]] const quint8* ReadSequenceTable(NSequenceKind kind, quint32 mode, const quint8* data, const quint8* dataEnd);
    void RunSequences(const quint8* data, const quint8* dataEnd, size_t sequenceCount);

    NInputPtr input;
    bool isInFrame = false;
    bool isFirstFrame = true;
    bool isLastBlock = false;
    bool hasChecksum = false;
    size_t maxBlockSize = 0;
    NXxHash64 contentHash;
    std::vector<quint8> packed;
    std::vector<quint8> literalBuffer;
    const quint8* literals = nullptr;
    size_t literalCount = 0;
    std::array<NHuffmanEntry, size_t{ 1 } << MAX_HUFFMAN_BITS> huffmanTable{};
    unsigned huffmanBits = 0; // 0 when there is no table yet
    std::array<NFseTable, 3> sequenceTables;
    std::array<quint32, 3> repeatOffsets{};
};

}
