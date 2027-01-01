#pragma once

#include "NByteBuilder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Writes the blocks of a ZFS pool one after another, and makes the pointers to them.
class NZfsStore final
{
public:
    static constexpr size_t POINTER_SIZE = 128;
    static constexpr quint64 SECTOR_SIZE = 4096;
    static constexpr unsigned SECTOR_SHIFT = 12;
    static constexpr size_t MAX_BLOCK = 128 * 1024;
    static constexpr quint64 TRANSACTION = 4; // all blocks belong to the same one
    // No block crosses a multiple of this, as the areas with free space are at least that large.
    static constexpr quint64 PART_SIZE = 16ULL * 1024 * 1024;

    using NPointer = std::array<quint8, POINTER_SIZE>;
    // The numbers that ZFS has for its ways to pack
    enum class NMethod : quint8
    {
        STORED = 2,
        ZLIB = 10, // level 6
        LZ4 = 15,
        ZSTD = 16
    };
    enum class NType : quint8
    {
        DIRECTORY = 1,
        NUMBERS = 2,
        CONFIG = 3,
        CONFIG_SIZE = 4,
        POINTERS = 5,
        POINTERS_HEADER = 6,
        SPACE_HEADER = 7,
        SPACE = 8,
        OBJECTS = 10,
        OBJECT_SET = 11,
        FOLDER = 12, // of datasets
        FOLDER_NAMES = 13,
        SNAPSHOT_NAMES = 14,
        PROPERTIES = 15,
        DATASET = 16,
        PLAIN_FILE = 19,
        FILE_NAMES = 20,
        MASTER = 21,
        DELETED = 22,
        NEXT_CLONES = 37,
        USED_SPACE = 39,
        ATTRIBUTES = 44,
        ATTRIBUTE_MASTER = 45,
        ATTRIBUTE_KINDS = 46,
        ATTRIBUTE_LAYOUTS = 47,
        DEAD_LIST = 50,
        DEAD_LIST_HEADER = 51,
        CLONES = 52,
        TABLE = 0xC4
    };
    struct NBlock
    {
        NType type = NType::PLAIN_FILE;
        int level = 0;
        quint64 count = 1; // of the blocks with data, or of the objects, that can be reached from here
    };
    struct NSums
    {
        quint64 used = 0;
        quint64 packed = 0;
        quint64 plain = 0;

        bool operator==(const NSums&) const = default;
    };
    struct NRange
    {
        quint64 start = 0;
        quint64 end = 0;

        bool operator==(const NRange&) const = default;
    };
    using NUse = std::function<void(quint64 address, std::span<const quint8> data)>;

    // canPack: for the blocks that are not from a file
    NZfsStore(quint64 start, bool canPack, NUse use);

    // Returns nothing if the data does not get smaller. Safe to use from several threads.
    [[nodiscard]] static std::vector<quint8> Pack(NMethod method, std::span<const quint8> data, NPackLevel level);
    // packed: the result of Pack, or empty
    [[nodiscard]] NPointer WriteData(std::span<const quint8> data, std::span<const quint8> packed, NMethod method);
    // For everything else. It is written twice.
    [[nodiscard]] NPointer Write(const std::vector<quint8>& data, const NBlock& block);

    [[nodiscard]] quint64 GetEnd() const;
    [[nodiscard]] const NSums& GetSums() const;
    [[nodiscard]] const std::vector<NRange>& GetRanges() const;

    [[nodiscard]] static quint64 GetCount(const NPointer& pointer);
    [[nodiscard]] static bool IsHole(const NPointer& pointer);
    // The sum at the end of blocks that no pointer leads to
    static void AddSum(std::vector<quint8>& data, quint64 offset);

private:
    [[nodiscard]] NPointer WriteBlock(std::span<const quint8> data, size_t plainSize, NMethod method, const NBlock& block, int copies);
    [[nodiscard]] quint64 FindPlace(quint64 size);

    quint64 end;
    bool canPack;
    NUse use;
    NSums sums;
    std::vector<NRange> ranges; // that are in use
};

}
