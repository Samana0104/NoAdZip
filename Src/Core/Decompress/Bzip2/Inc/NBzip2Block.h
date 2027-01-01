#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// Decodes single BZip2 blocks. Blocks do not depend on each other.
class NBzip2Block final
{
public:
    static constexpr size_t SIZE_PER_LEVEL = 100000;
    static constexpr quint32 MAX_LEVEL = 9;

    // Decodes the block that starts at the reader, after its magic number, and adds the data to out.
    // hasHeader: standard blocks begin with a checksum, blocks in ALZ files do not.
    void Decode(NMsbBitReader& reader, quint32 level, bool hasHeader, std::vector<quint8>& out);

    // The checksum of a block
    [[nodiscard]] static quint32 GetCrc(const quint8* data, size_t size);

private:
    static constexpr size_t MAX_SYMBOLS = 258;
    static constexpr size_t MAX_TABLES = 6;
    static constexpr quint32 MAX_PATHS = 1024;
    static constexpr quint32 LANE_COUNT = 16;
    static constexpr quint32 PATH_MARK = 1U << 31; // The links need only 28 bits.
    static constexpr size_t MAX_SELECTORS = 18002; // encoders may write more, but only this many can be used

    void ReadTables(NMsbBitReader& reader);
    void ReadSymbols(NMsbBitReader& reader, size_t maxSize);
    void Restore(quint32 origin, std::vector<quint8>& out);
    // Fills paths and pathData. The data starts with paths[0]. first: the link of the first byte
    void FollowLinks(quint32 first);

    std::array<quint8, 256> usedBytes{};
    quint32 usedCount = 0;
    std::array<NHuffmanTable<MAX_SYMBOLS>, MAX_TABLES> tables;
    std::array<quint8, MAX_SELECTORS> selectors{};
    size_t selectorCount = 0;
    std::array<quint32, 256> byteCounts{};
    std::vector<quint32> links; // the decoded symbols, then also the order in which to read them
    size_t blockSize = 0;

    // A part of the data in pathData
    struct NPath
    {
        quint32 start = 0;
        quint32 size = 0;
        quint32 next = 0; // the path with the data after this one
    };
    std::array<NPath, MAX_PATHS> paths;
    std::unique_ptr<quint8[]> pathData; // Each lane has its own part, with room for the whole block.
    quint32 pathCapacity = 0;           // of each lane
};

}
