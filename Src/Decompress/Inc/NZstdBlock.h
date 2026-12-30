#pragma once

#include "NFseTable.h"
#include "NInputBuffer.h"
#include "NZstdHuffman.h"

namespace NoAdZip
{

// One block of a Zstandard frame. The work has three parts, because only the last one needs the data before the block:
// Read and Write have to run in the order of the blocks, but Unpack can run on any thread in between.
class NZstdBlock final
{
public:
    static constexpr size_t MAX_SIZE = 128 * 1024;

    // One item of a sequence table, with everything that belongs to its symbol
    struct NSequenceEntry
    {
        quint32 base;
        quint16 nextBase;
        quint8 extraBits;
        quint8 bitCount;
    };
    struct NSequenceTable
    {
        std::array<NSequenceEntry, size_t{ 1 } << NFseTable::MAX_BITS> entries;
        unsigned bits = 0;
    };
    // The tables of the last block, which the next one can use again. nullptr if there are none yet
    struct NTables
    {
        std::shared_ptr<const NZstdHuffman> huffman;
        std::array<std::shared_ptr<const NSequenceTable>, 3> sequences;
    };
    // The last distances
    using NOffsets = std::array<quint32, 3>;

    NZstdBlock();

    // Reads the block header and the block. maxBlockSize: how much data the block can hold
    void Read(NInputBuffer& input, size_t maxBlockSize, NTables& tables);
    [[nodiscard]] bool IsLast() const;
    void Unpack();
    // Writes the data to out, and returns its size. Up to 32 bytes more are used. start: the first byte that matches can reach
    [[nodiscard]] size_t Write(const quint8* start, quint8* out, NOffsets& offsets) const;

private:
    static constexpr size_t PADDING = 32; // copies and bit readers may touch this many bytes around the data

    enum class NSequenceKind
    {
        LITERAL_LENGTH,
        OFFSET,
        MATCH_LENGTH
    };
    enum class NLiteralsKind
    {
        READY,
        ONE_STREAM,
        FOUR_STREAMS
    };
    struct NSequence
    {
        quint32 literalLength;
        quint32 matchLength;
        quint32 offset; // 1 to 3 for one of the last distances, otherwise the distance + 3
    };
    struct NKindInfo;

    [[nodiscard]] const quint8* ReadLiterals(const quint8* data, const quint8* dataEnd);
    [[nodiscard]] static const NKindInfo& GetInfo(NSequenceKind kind);
    [[nodiscard]] static std::shared_ptr<const NSequenceTable> MakeTable(NSequenceKind kind, const NFseTable& fse);
    [[nodiscard]] const quint8* ReadTable(NSequenceKind kind, quint32 mode, const quint8* data, const quint8* dataEnd);
    void UnpackSequences();

    size_t maxSize = 0;
    quint32 kind = 0;
    size_t size = 0; // in the block header
    bool isLast = false;
    std::vector<quint8> packed;
    NTables tables;

    NLiteralsKind literalsKind = NLiteralsKind::READY;
    const quint8* literals = nullptr;
    const quint8* literalsEnd = nullptr; // of the packed literals
    size_t literalCount = 0;
    std::vector<quint8> literalBuffer;

    const quint8* sequenceData = nullptr;
    const quint8* sequenceEnd = nullptr;
    size_t sequenceCount = 0;
    std::vector<NSequence> sequences;
};

}
