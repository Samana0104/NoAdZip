#pragma once

#include "NZfsStore.h"

namespace NoAdZip
{

// A file, a folder, or a table of ZFS while it is written. Its blocks come one by one.
class NZfsObject final
{
public:
    static constexpr size_t SIZE = 512;
    static constexpr size_t MAX_BONUS = 320;

    using NType = NZfsStore::NType;
    using NPointer = NZfsStore::NPointer;

    // What is left when all blocks are written
    struct NResult
    {
        std::vector<NPointer> pointers;
        int levels = 1;
        quint64 blockCount = 1;
        quint64 used = 0;
    };
    struct NHead
    {
        NType type = NType::PLAIN_FILE;
        size_t blockSize = NZfsStore::SECTOR_SIZE;
        NType bonusType{};
        QByteArray bonus{};
        bool isCounted = false;         // for the space that a user has
        std::optional<NPointer> more{}; // to a block with more bonus data
    };

    // maxPointers: how many fit next to the other data of the object
    NZfsObject(NZfsStore& store, NType type, size_t maxPointers);

    void Add(const NPointer& pointer);
    // Writes the block and adds it.
    void AddBlock(const std::vector<quint8>& data, quint64 count = 1);
    [[nodiscard]] NResult Finish(int minLevels = 1);

    // Up to three, if there is no other data. Files have only one.
    [[nodiscard]] static size_t GetMaxPointers(const NHead& head);
    [[nodiscard]] static std::vector<quint8> Describe(const NHead& head, const NResult& result);

private:
    void WriteBranch(size_t level);

    NZfsStore& store;
    NType type;
    size_t maxPointers;
    std::vector<std::vector<NPointer>> levels;
    quint64 blockCount = 0;
    quint64 usedBefore;
};

}
