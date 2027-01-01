#pragma once

#include "NApfsObject.h"

namespace NoAdZip
{

// Makes the B-trees of APFS, which hold the files and most other lists.
class NApfsTree final
{
public:
    NApfsTree() = delete;

    using NBytes = NApfsObject::NBytes;

    struct NRecord
    {
        NBytes key;
        NBytes value;
    };

    struct NSettings
    {
        quint32 content = 0; // one of the trees of NApfsObject
        quint32 storage = 0; // VIRTUAL, PHYSICAL or EPHEMERAL
        quint32 keySize = 0; // 0 if the sizes differ
        quint32 valueSize = 0;
        bool canMissValues = false;
    };

    struct NNode
    {
        quint64 id = 0;
        NBytes block;
    };

    // records: in the right order. nextId: gives a number for each new node, which is its place if the tree is physical
    // The last node is the root.
    [[nodiscard]] static std::vector<NNode> Make(std::vector<NRecord> records, const NSettings& settings, const std::function<quint64()>& nextId);

private:
    // About the whole tree, for the root
    struct NTotals
    {
        size_t longestKey = 0;
        size_t longestValue = 0;
        quint64 recordCount = 0;
        quint64 nodeCount = 0;
    };

    [[nodiscard]] static size_t GetPlaceSize(const NSettings& settings);
    [[nodiscard]] static size_t GetPlacesSize(size_t recordCount, bool isLeaf, const NSettings& settings);
    [[nodiscard]] static std::vector<std::span<const NRecord>> Split(const std::vector<NRecord>& records, bool isLeaf, const NSettings& settings);
    [[nodiscard]] static NBytes MakeContent(std::span<const NRecord> records, quint16 level, const NSettings& settings, const NTotals* totals);
};

}
