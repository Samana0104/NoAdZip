#include "NApfsTree.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t DATA_POS = 56;                                                  // behind the header of a node
constexpr size_t ROOT_INFO_SIZE = 40;                                            // at the end of the root
constexpr size_t MAX_SIZE = NApfsObject::BLOCK_SIZE - DATA_POS - ROOT_INFO_SIZE; // of the records, in every node

}

// Nodes start with the places of the keys and values, and with their sizes if they differ. This is the room for one record.
size_t NApfsTree::GetPlaceSize(const NSettings& settings)
{
    return (settings.keySize > 0 ? 2 : 4) * sizeof(quint16);
}

// Trees with fixed sizes have room for all records that could ever fit, and others for at least one.
size_t NApfsTree::GetPlacesSize(size_t recordCount, bool isLeaf, const NSettings& settings)
{
    const size_t valueSize = isLeaf ? settings.valueSize : sizeof(quint64);
    const size_t maxCount = (NApfsObject::BLOCK_SIZE - DATA_POS) / (settings.keySize + valueSize + GetPlaceSize(settings));
    const size_t count = settings.keySize > 0 ? maxCount : std::max<size_t>(recordCount, 1);
    return count * GetPlaceSize(settings);
}

std::vector<std::span<const NApfsTree::NRecord>> NApfsTree::Split(const std::vector<NRecord>& records, bool isLeaf, const NSettings& settings)
{
    std::vector<std::span<const NRecord>> nodes;
    size_t start = 0;
    size_t size = 0; // of the keys and values
    for(size_t index = 0; index < records.size(); index++)
    {
        const size_t recordSize = records[index].key.size() + records[index].value.size();
        if(size + recordSize + GetPlacesSize(index - start + 1, isLeaf, settings) > MAX_SIZE)
        {
            nodes.push_back(std::span(records).subspan(start, index - start));
            start = index;
            size = 0;
        }
        size += recordSize;
    }
    nodes.push_back(std::span(records).subspan(start));
    return nodes;
}

// totals: only for the root
NApfsTree::NBytes NApfsTree::MakeContent(std::span<const NRecord> records, quint16 level, const NSettings& settings, const NTotals* totals)
{
    constexpr quint16 IS_ROOT = 1;
    constexpr quint16 IS_LEAF = 2;
    constexpr quint16 HAS_FIXED_SIZES = 4;
    constexpr quint16 NOWHERE = 0xFFFF;
    const bool isFixed = settings.keySize > 0;
    NByteBuilder places;
    NByteBuilder keys;
    NBytes values; // from the end of the node to its start
    for(const NRecord& record : records)
    {
        places.AddLe(static_cast<quint16>(keys.GetBytes().size()));
        if(!isFixed)
        {
            places.AddLe(static_cast<quint16>(record.key.size()));
        }
        keys.AddBytes(record.key);
        values.insert(values.end(), record.value.rbegin(), record.value.rend());
        places.AddLe(static_cast<quint16>(values.size()));
        if(!isFixed)
        {
            places.AddLe(static_cast<quint16>(record.value.size()));
        }
    }
    std::ranges::reverse(values);
    const size_t missingPlaces = GetPlacesSize(records.size(), level == 0, settings) - places.GetBytes().size();
    places.AddBytes(QByteArray(static_cast<qsizetype>(missingPlaces), '\0'));

    const size_t room = NApfsObject::BLOCK_SIZE - DATA_POS - (totals ? ROOT_INFO_SIZE : 0);
    const size_t freeSize = room - places.GetBytes().size() - keys.GetBytes().size() - values.size();
    NByteBuilder out;
    out.AddLe(static_cast<quint16>((totals ? IS_ROOT : 0) | (level == 0 ? IS_LEAF : 0) | (isFixed ? HAS_FIXED_SIZES : 0)));
    out.AddLe(level);
    out.AddLe(static_cast<quint32>(records.size()));
    out.AddLe(quint16{ 0 });
    out.AddLe(static_cast<quint16>(places.GetBytes().size()));
    out.AddLe(static_cast<quint16>(keys.GetBytes().size()));
    out.AddLe(static_cast<quint16>(freeSize));
    for(int count = 0; count < 2; count++) // the lists of free keys and values, which are empty
    {
        out.AddLe(NOWHERE);
        out.AddLe(quint16{ 0 });
    }
    out.AddBytes(places.GetBytes());
    out.AddBytes(keys.GetBytes());
    out.AddBytes(QByteArray(static_cast<qsizetype>(freeSize), '\0'));
    out.AddBytes(values);
    if(totals)
    {
        constexpr quint32 CAN_MISS_VALUES = 0x4;
        constexpr quint32 IS_EPHEMERAL = 0x8;
        constexpr quint32 IS_PHYSICAL = 0x10;
        constexpr quint32 IS_NOT_ALIGNED = 0x40;
        out.AddLe((settings.canMissValues ? CAN_MISS_VALUES : 0) | (settings.storage == NApfsObject::EPHEMERAL ? IS_EPHEMERAL : 0) | (settings.storage == NApfsObject::PHYSICAL ? IS_PHYSICAL : 0) | (isFixed ? 0 : IS_NOT_ALIGNED));
        out.AddLe(static_cast<quint32>(NApfsObject::BLOCK_SIZE));
        out.AddLe(settings.keySize);
        out.AddLe(settings.valueSize);
        out.AddLe(static_cast<quint32>(totals->longestKey));
        out.AddLe(static_cast<quint32>(totals->longestValue));
        out.AddLe(totals->recordCount);
        out.AddLe(totals->nodeCount);
    }
    return out.GetBytes();
}

std::vector<NApfsTree::NNode> NApfsTree::Make(std::vector<NRecord> records, const NSettings& settings, const std::function<quint64()>& nextId)
{
    NTotals totals{ settings.keySize, settings.valueSize, records.size(), 0 };
    for(const NRecord& record : records)
    {
        totals.longestKey = std::max(totals.longestKey, record.key.size());
        totals.longestValue = std::max(totals.longestValue, record.value.size());
    }

    std::vector<NNode> nodes;
    quint16 level = 0;
    bool isDone = false;
    while(!isDone)
    {
        const std::vector<std::span<const NRecord>> parts = Split(records, level == 0, settings);
        isDone = parts.size() == 1;
        totals.nodeCount += parts.size();
        std::vector<NRecord> above;
        for(const std::span<const NRecord> part : parts)
        {
            const quint64 id = nextId();
            const quint32 type = settings.storage | (isDone ? NApfsObject::TREE_ROOT : NApfsObject::TREE_NODE);
            nodes.push_back({ id, NApfsObject::Make(id, type, settings.content, MakeContent(part, level, settings, isDone ? &totals : nullptr)) });
            if(!isDone)
            {
                NByteBuilder link;
                link.AddLe(id);
                above.push_back({ part.front().key, link.GetBytes() });
            }
        }
        records = std::move(above);
        level++;
    }
    return nodes;
}

}
