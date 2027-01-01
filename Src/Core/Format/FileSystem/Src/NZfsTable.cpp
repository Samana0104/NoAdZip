#include "NZfsTable.h"

#include "NArchiveError.h"
#include "NCrc64.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SALT = 0x4E6F41645A6970 | 1; // any number
constexpr quint64 SMALL_TABLE = (1ULL << 63) + 3;
constexpr quint64 TABLE_HEADER = (1ULL << 63) + 1;
constexpr quint64 TABLE_LEAF = 1ULL << 63;
constexpr unsigned HASH_BITS = 64;

constexpr size_t BLOCK_SIZE = 16384;
constexpr unsigned LEAF_SHIFT = 9; // places for hashes in a leaf
constexpr size_t LEAF_HEADER = 48;
constexpr size_t PIECE_SIZE = 24;
constexpr size_t PIECE_DATA = 21;
constexpr size_t PIECES_START = LEAF_HEADER + (size_t{ 1 } << LEAF_SHIFT) * sizeof(quint16);
constexpr size_t PIECE_COUNT = (BLOCK_SIZE - PIECES_START) / PIECE_SIZE;
constexpr quint16 END = 0xFFFF;

}

void NZfsTable::AddItem(const QByteArray& name, quint8 itemSize, const QByteArray& data)
{
    constexpr quint64 USED_BITS = ~((1ULL << 36) - 1); // the highest 28
    const quint64 hash = ~NCrc64::Update(~SALT, reinterpret_cast<const quint8*>(name.constData()), static_cast<size_t>(name.size()));
    this->items.push_back({ name + '\0', itemSize, data, hash & USED_BITS });
}

void NZfsTable::Add(const QByteArray& name, quint64 value)
{
    QByteArray data(sizeof(value), Qt::Uninitialized);
    qToBigEndian(value, data.data());
    AddItem(name, sizeof(value), data);
}

void NZfsTable::AddText(const QByteArray& name, const QByteArray& text)
{
    AddItem(name, 1, text + '\0');
}

void NZfsTable::AddNumbers(const QByteArray& name, std::span<const quint16> values)
{
    QByteArray data(static_cast<qsizetype>(values.size_bytes()), Qt::Uninitialized);
    qToBigEndian<quint16>(values.data(), static_cast<qsizetype>(values.size()), data.data());
    AddItem(name, sizeof(quint16), data);
}

NZfsTable::NResult NZfsTable::Finish()
{
    constexpr size_t MAX_SMALL = 2047;
    constexpr qsizetype MAX_SMALL_NAME = 50;
    std::ranges::sort(this->items, {}, [](const NItem& item)
                      {
                          return std::tie(item.hash, item.name);
                      });
    for(size_t index = 1; index < this->items.size(); index++)
    {
        this->items[index].order = this->items[index].hash == this->items[index - 1].hash ? this->items[index - 1].order + 1 : 0;
    }
    const bool isSmall = this->items.size() <= MAX_SMALL && std::ranges::all_of(this->items, [](const NItem& item)
                                                                                {
                                                                                    return item.itemSize == sizeof(quint64) && item.data.size() == sizeof(quint64) && item.name.size() <= MAX_SMALL_NAME;
                                                                                });
    const NResult result = isSmall ? MakeSmall() : MakeLarge();
    return result;
}

NZfsTable::NResult NZfsTable::MakeSmall() const
{
    constexpr size_t ITEM_SIZE = 64;
    constexpr size_t UNIT = 512;
    NByteBuilder out;
    out.AddLe(SMALL_TABLE);
    out.AddLe(SALT);
    out.Pad(ITEM_SIZE);
    for(const NItem& item : this->items)
    {
        out.AddLe(qFromBigEndian<quint64>(item.data.constData()));
        out.AddLe(item.order);
        out.AddLe(quint16{ 0 });
        out.AddBytes(item.name);
        out.Pad(ITEM_SIZE);
    }
    out.Pad(UNIT);
    return { out.GetBytes().size(), { out.GetBytes() } };
}

size_t NZfsTable::CountPieces(const NItem& item)
{
    const auto count = [](qsizetype size)
    {
        return (static_cast<size_t>(size) + PIECE_DATA - 1) / PIECE_DATA;
    };
    return 1 + count(item.name.size()) + count(item.data.size());
}

void NZfsTable::Split(std::vector<NLeaf>& leaves, const NLeaf& leaf)
{
    constexpr unsigned MAX_DEPTH = 28;
    size_t pieces = 0;
    for(const NItem& item : leaf.items)
    {
        pieces += CountPieces(item);
    }
    if(pieces <= PIECE_COUNT)
    {
        leaves.push_back(leaf);
        return;
    }
    if(leaf.depth == MAX_DEPTH)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint64 middle = ((leaf.prefix << 1) | 1) << (HASH_BITS - leaf.depth - 1);
    const auto second = std::ranges::lower_bound(leaf.items, middle, {}, &NItem::hash);
    const size_t firstCount = static_cast<size_t>(second - leaf.items.begin());
    Split(leaves, { leaf.items.first(firstCount), leaf.depth + 1, leaf.prefix << 1 });
    Split(leaves, { leaf.items.subspan(firstCount), leaf.depth + 1, (leaf.prefix << 1) | 1 });
}

// A list with all starts of hashes leads to the leaves. It is in the first block if it fits there.
NZfsTable::NResult NZfsTable::MakeLarge() const
{
    constexpr quint64 MAGIC = 0x2F52AB2AB;
    constexpr unsigned INNER_SHIFT = 10;
    std::vector<NLeaf> leaves;
    Split(leaves, { this->items, 0, 0 });
    const unsigned shift = std::max(INNER_SHIFT, std::ranges::max(leaves, {}, &NLeaf::depth).depth);
    const size_t listBlocks = shift == INNER_SHIFT ? 0 : (sizeof(quint64) << shift) / BLOCK_SIZE;
    const quint64 firstLeaf = 1 + listBlocks;

    NByteBuilder list;
    for(size_t index = 0; index < leaves.size(); index++)
    {
        for(quint64 place = 0; place < 1ULL << (shift - leaves[index].depth); place++)
        {
            list.AddLe(firstLeaf + index);
        }
    }
    NByteBuilder header;
    header.AddLe(TABLE_HEADER);
    header.AddLe(MAGIC);
    header.AddLe(quint64{ listBlocks == 0 ? 0U : 1U });
    header.AddLe(quint64{ listBlocks });
    header.AddLe(quint64{ shift });
    header.AddLe(quint64{ 0 }); // the list is not being moved
    header.AddLe(quint64{ 0 });
    header.AddLe(firstLeaf + leaves.size());
    header.AddLe(quint64{ leaves.size() });
    header.AddLe(quint64{ this->items.size() });
    header.AddLe(SALT);
    header.Pad(BLOCK_SIZE / 2);

    NResult result;
    result.blockSize = BLOCK_SIZE;
    if(listBlocks == 0)
    {
        header.AddBytes(list.GetBytes());
    }
    header.Pad(BLOCK_SIZE);
    result.blocks.push_back(header.GetBytes());
    for(size_t block = 0; block < listBlocks; block++)
    {
        const std::span<const quint8> part = std::span(list.GetBytes()).subspan(block * BLOCK_SIZE, BLOCK_SIZE);
        result.blocks.emplace_back(part.begin(), part.end());
    }
    for(const NLeaf& leaf : leaves)
    {
        result.blocks.push_back(MakeLeaf(leaf));
    }
    return result;
}

std::vector<quint8> NZfsTable::MakeLeaf(const NLeaf& leaf)
{
    constexpr quint32 MAGIC = 0x2AB1EAF;
    constexpr quint8 ITEM = 252;
    constexpr quint8 BYTES = 251;
    constexpr quint8 FREE = 253;
    std::vector<quint16> places(size_t{ 1 } << LEAF_SHIFT, END); // by hash
    NByteBuilder pieces;
    quint16 next = 0;
    const auto addChain = [&pieces, &next](const QByteArray& data)
    {
        for(qsizetype start = 0; start < data.size(); start += PIECE_DATA)
        {
            QByteArray part = data.mid(start, PIECE_DATA);
            const bool isLast = start + static_cast<qsizetype>(PIECE_DATA) >= data.size();
            part.resize(PIECE_DATA, '\0');
            pieces.AddU8(BYTES);
            pieces.AddBytes(part);
            next++;
            pieces.AddLe(isLast ? END : next);
        }
    };
    // Items with the same place are linked in their order, so the last one is written first.
    for(const NItem& item : std::views::reverse(leaf.items))
    {
        const size_t itemSize = item.itemSize;
        const quint16 self = next++;
        const quint16 name = next;
        const quint16 value = static_cast<quint16>(name + (static_cast<size_t>(item.name.size()) + PIECE_DATA - 1) / PIECE_DATA);
        quint16& place = places[(item.hash >> (HASH_BITS - LEAF_SHIFT - leaf.depth)) & (places.size() - 1)];
        pieces.AddU8(ITEM);
        pieces.AddU8(item.itemSize);
        pieces.AddLe(std::exchange(place, self));
        pieces.AddLe(name);
        pieces.AddLe(static_cast<quint16>(item.name.size()));
        pieces.AddLe(value);
        pieces.AddLe(static_cast<quint16>(static_cast<size_t>(item.data.size()) / itemSize));
        pieces.AddLe(item.order);
        pieces.AddLe(item.hash);
        addChain(item.name);
        addChain(item.data);
    }
    const quint16 firstFree = next < PIECE_COUNT ? next : END;
    const quint16 freeCount = static_cast<quint16>(PIECE_COUNT - next);
    while(next < PIECE_COUNT)
    {
        next++;
        pieces.AddU8(FREE);
        pieces.AddBytes(QByteArray(PIECE_DATA, '\0'));
        pieces.AddLe(next < PIECE_COUNT ? next : END);
    }
    NByteBuilder out;
    out.AddLe(TABLE_LEAF);
    out.AddLe(quint64{ 0 });
    out.AddLe(leaf.prefix);
    out.AddLe(MAGIC);
    out.AddLe(freeCount);
    out.AddLe(static_cast<quint16>(leaf.items.size()));
    out.AddLe(static_cast<quint16>(leaf.depth));
    out.AddLe(firstFree);
    out.Pad(LEAF_HEADER);
    for(const quint16 place : places)
    {
        out.AddLe(place);
    }
    out.AddBytes(pieces.GetBytes());
    out.Pad(BLOCK_SIZE);
    return out.GetBytes();
}

}
