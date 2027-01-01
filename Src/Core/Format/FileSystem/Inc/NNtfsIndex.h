#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Makes a sorted list of NTFS, such as the names in a folder. If it does not fit into the record of the folder, it becomes a tree of blocks.
class NNtfsIndex final
{
public:
    struct NEntry
    {
        quint64 file = 0; // which the key belongs to, or 0 if there is data
        std::vector<quint8> key;
        std::vector<quint8> data;
    };
    struct NSorting
    {
        quint32 attribute = 0; // the kind of the key if it is an attribute
        quint32 rule = 0;
    };

    static constexpr size_t BLOCK_SIZE = 4096;

    // entries: in the order of the rule. maxRootSize: for what stays in the record
    NNtfsIndex(const std::vector<NEntry>& entries, const NSorting& sorting, size_t maxRootSize);

    [[nodiscard]] const std::vector<quint8>& GetRoot() const;
    [[nodiscard]] const std::vector<quint8>& GetBlocks() const;

    // Each sector ends with a number that shows if it was written completely. The original ends move to a list.
    static void ProtectSectors(std::span<quint8> block, size_t listPosition);

private:
    // One level of the tree: an entry, and the block with what comes before it
    struct NLevel
    {
        std::vector<std::vector<quint8>> entries;
        std::vector<quint64> children; // one more than entries, or none at the bottom
    };

    [[nodiscard]] static std::vector<quint8> MakeEntry(const NEntry& entry);
    [[nodiscard]] static size_t GetSize(const NLevel& level);
    // The entries with the links to their blocks, and the mark at the end
    [[nodiscard]] static std::vector<quint8> Join(const NLevel& level);
    // Puts all entries into blocks, and returns the ones between them.
    [[nodiscard]] NLevel Split(const NLevel& level);
    void AddBlock(const NLevel& level);

    std::vector<quint8> root;
    std::vector<quint8> blocks;
};

}
