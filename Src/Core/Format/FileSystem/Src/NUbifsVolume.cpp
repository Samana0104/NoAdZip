#include "NUbifsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockUnpacker.h"
#include "NByteParser.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NPieceSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x06101831;
constexpr quint64 HEADER_SIZE = 24;
constexpr quint32 ALIGNMENT = 8;
constexpr quint32 ROOT = 1;
constexpr quint32 LOG_START = 3; // after the superblock and two master blocks

constexpr quint8 INODE_NODE = 0;
constexpr quint8 DATA_NODE = 1;
constexpr quint8 NAME_NODE = 2;
constexpr quint8 CUT_NODE = 4; // a file got shorter
constexpr quint8 SUPER_NODE = 6;
constexpr quint8 MASTER_NODE = 7;
constexpr quint8 REFERENCE_NODE = 8;
constexpr quint8 INDEX_NODE = 9;
constexpr quint8 COMMIT_NODE = 10;

constexpr unsigned TYPE_SHIFT = 29; // in the lower half of a key
constexpr quint32 VALUE_MASK = (1U << TYPE_SHIFT) - 1;
constexpr quint8 INODE_KEY = 0;
constexpr quint8 DATA_KEY = 1;
constexpr quint8 NAME_KEY = 2;

constexpr quint64 DATA_BLOCK = 4096;
constexpr quint64 DATA_HEADER = 48;
constexpr quint64 INODE_HEADER = 160;
constexpr size_t MAX_ITEMS = 100'000'000;

[[nodiscard]] constexpr quint64 MakeKey(quint64 inode, quint8 type, quint32 value)
{
    return (inode << 32) | (quint64{ type } << TYPE_SHIFT) | value;
}

[[nodiscard]] quint64 ReadKey(NByteParser& parser)
{
    const quint64 inode = parser.ReadLe32();
    return (inode << 32) | parser.ReadLe32();
}

}

NUbifsVolume::NUbifsVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint32 IS_ENCRYPTED = 0x10;
    constexpr quint64 SUPER_SIZE = 4096;
    constexpr quint64 MAX_BLOCK = 64ULL * 1024 * 1024;
    constexpr quint64 MIN_BLOCK = 4096;
    NByteParser super(this->file->ReadBlock(0, SUPER_SIZE));
    super.Seek(28);
    const quint32 flags = super.ReadLe32();
    super.Skip(sizeof(quint32));
    this->blockSize = super.ReadLe32();
    super.Seek(56);
    const quint32 logBlocks = super.ReadLe32();
    if(this->blockSize < MIN_BLOCK || this->blockSize > MAX_BLOCK)
    {
        ThrowDamaged();
    }
    if((flags & IS_ENCRYPTED) != 0)
    {
        ThrowUnsupported(QStringLiteral("UBIFS encryption"));
    }
    this->blockCount = this->file->GetSize() / this->blockSize;

    // The newest master node says where the index is.
    std::optional<NNode> master;
    for(quint32 block = 1; block < LOG_START; block++)
    {
        for(const NNode& node : ScanBlock(block, 0))
        {
            if(node.type == MASTER_NODE && (!master || node.number > master->number))
            {
                master = node;
            }
        }
    }
    if(!master)
    {
        ThrowDamaged();
    }
    NByteParser parser(master->data);
    parser.Seek(44);
    const quint32 logBlock = parser.ReadLe32();
    NPlace root;
    root.block = parser.ReadLe32();
    root.offset = parser.ReadLe32();
    root.size = parser.ReadLe32();
    ReadIndex(root, -1, 0);
    std::ranges::stable_sort(this->items, {}, &NItem::key);
    ReplayJournal(logBlock, logBlocks);
}

bool NUbifsVolume::IsMatch(const NFileReader& file)
{
    constexpr qsizetype TYPE_PLACE = 20;
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    return static_cast<quint64>(head.size()) == HEADER_SIZE && qFromLittleEndian<quint32>(head.constData()) == MAGIC && head.at(TYPE_PLACE) == SUPER_NODE;
}

quint64 NUbifsVolume::GetOffset(const NPlace& place) const
{
    if(place.block >= this->blockCount || place.offset > this->blockSize || place.size > this->blockSize - place.offset)
    {
        ThrowDamaged();
    }
    return place.block * this->blockSize + place.offset;
}

QByteArray NUbifsVolume::ReadNodeAt(const NPlace& place, std::optional<quint8> type) const
{
    constexpr qsizetype CHECKED_START = 8;
    constexpr qsizetype TYPE_PLACE = 20;
    if(place.size < HEADER_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray node = this->file->ReadBlock(GetOffset(place), place.size);
    const quint32 crc = ~NCrc32::Update(0, reinterpret_cast<const quint8*>(node.constData()) + CHECKED_START, place.size - CHECKED_START);
    const bool isValid = qFromLittleEndian<quint32>(node.constData()) == MAGIC && (!type || node.at(TYPE_PLACE) == *type);
    if(!isValid)
    {
        ThrowDamaged();
    }
    if(crc != qFromLittleEndian<quint32>(node.constData() + sizeof(quint32)) && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    return node;
}

std::vector<NUbifsVolume::NNode> NUbifsVolume::ScanBlock(quint32 block, quint32 offset) const
{
    std::vector<NNode> nodes;
    if(block >= this->blockCount || offset >= this->blockSize)
    {
        return nodes; // reserved, but nothing was written
    }
    const QByteArray data = this->file->ReadBlock(block * this->blockSize, this->blockSize);
    quint64 position = offset;
    while(position + HEADER_SIZE <= this->blockSize)
    {
        const char* const head = data.constData() + position;
        if(qFromLittleEndian<quint32>(head) != MAGIC)
        {
            // There can be zeros between two nodes.
            if(qFromLittleEndian<quint64>(head) != 0)
            {
                break;
            }
            position += ALIGNMENT;
            continue;
        }
        NNode node;
        node.number = qFromLittleEndian<quint64>(head + 8);
        node.place = { block, static_cast<quint32>(position), qFromLittleEndian<quint32>(head + 16) };
        node.type = static_cast<quint8>(head[20]);
        if(node.place.size < HEADER_SIZE || node.place.size > this->blockSize - position)
        {
            break;
        }
        try
        {
            node.data = ReadNodeAt(node.place, std::nullopt);
        }
        catch(const NArchiveError&)
        {
            break; // writing it was interrupted
        }
        position += (quint64{ node.place.size } + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        nodes.push_back(std::move(node));
    }
    return nodes;
}

void NUbifsVolume::ReadIndex(const NPlace& place, int level, int depth)
{
    constexpr quint64 INDEX_HEADER = 28;
    constexpr quint64 MIN_BRANCH = 20;
    constexpr int MAX_DEPTH = 64;
    const QByteArray node = ReadNodeAt(place, INDEX_NODE);
    NByteParser parser(node);
    parser.Seek(HEADER_SIZE);
    const quint16 count = parser.ReadLe16();
    const int nodeLevel = parser.ReadLe16();
    if(depth > MAX_DEPTH || (level >= 0 && nodeLevel != level) || this->items.size() > MAX_ITEMS)
    {
        ThrowDamaged();
    }
    if(count == 0)
    {
        return;
    }
    const quint64 branchSize = (place.size - INDEX_HEADER) / count; // signed images have a hash in each one
    if(branchSize < MIN_BRANCH)
    {
        ThrowDamaged();
    }
    for(quint16 index = 0; index < count; index++)
    {
        parser.Seek(INDEX_HEADER + index * branchSize);
        NItem item;
        item.place.block = parser.ReadLe32();
        item.place.offset = parser.ReadLe32();
        item.place.size = parser.ReadLe32();
        item.key = ReadKey(parser);
        if(nodeLevel == 0)
        {
            this->items.push_back(item);
        }
        else
        {
            ReadIndex(item.place, nodeLevel - 1, depth + 1);
        }
    }
}

void NUbifsVolume::ReplayJournal(quint32 logBlock, quint32 logBlocks)
{
    const quint32 logEnd = static_cast<quint32>(std::min<quint64>(quint64{ LOG_START } + logBlocks, this->blockCount));
    const std::vector<NNode> first = ScanBlock(logBlock, 0);
    if(first.empty() || first.front().type != COMMIT_NODE)
    {
        return;
    }
    const quint64 commitNumber = first.front().number;
    std::vector<NNode> nodes;
    std::set<std::pair<quint32, quint32>> places;
    for(quint32 block = LOG_START; block < logEnd; block++)
    {
        for(const NNode& node : ScanBlock(block, 0))
        {
            if(node.type == REFERENCE_NODE && node.number > commitNumber)
            {
                NByteParser parser(node.data);
                parser.Seek(HEADER_SIZE);
                const quint32 newBlock = parser.ReadLe32();
                places.emplace(newBlock, parser.ReadLe32());
            }
        }
    }
    for(const auto& [block, offset] : places)
    {
        for(NNode& node : ScanBlock(block, offset))
        {
            nodes.push_back(std::move(node));
        }
    }
    std::ranges::stable_sort(nodes, {}, &NNode::number);
    for(const NNode& node : nodes)
    {
        ApplyNode(node);
    }

    // Joins both lists.
    std::ranges::sort(this->deleted);
    std::vector<std::pair<quint64, quint64>> ranges;
    for(const auto& range : this->deleted)
    {
        if(!ranges.empty() && range.first <= ranges.back().second)
        {
            ranges.back().second = std::max(ranges.back().second, range.second);
        }
        else
        {
            ranges.push_back(range);
        }
    }
    std::erase_if(this->items, [this, &ranges](const NItem& item)
                  {
                      const auto next = std::ranges::upper_bound(ranges, item.key, {}, &std::pair<quint64, quint64>::first);
                      const bool isDeleted = next != ranges.begin() && std::prev(next)->second >= item.key;
                      return isDeleted || this->newItems.contains(item.key);
                  });
    for(const auto& [key, place] : this->newItems)
    {
        this->items.push_back({ key, place });
    }
    std::ranges::stable_sort(this->items, {}, &NItem::key);
    this->newItems.clear();
    this->deleted.clear();
}

void NUbifsVolume::ApplyNode(const NNode& node)
{
    constexpr quint64 KEY_OFFSET = 24;
    constexpr quint64 LINK_OFFSET = 92;
    const auto erase = [this](quint64 first, quint64 last)
    {
        this->deleted.emplace_back(first, last);
        this->newItems.erase(this->newItems.lower_bound(first), this->newItems.upper_bound(last));
    };
    NByteParser parser(node.data);
    parser.Seek(KEY_OFFSET);
    switch(node.type)
    {
    case INODE_NODE:
    {
        const quint64 key = ReadKey(parser);
        parser.Seek(LINK_OFFSET);
        if(parser.ReadLe32() == 0)
        {
            erase(key, key | std::numeric_limits<quint32>::max());
        }
        else
        {
            this->newItems.insert_or_assign(key, node.place);
        }
        break;
    }
    case DATA_NODE:
        this->newItems.insert_or_assign(ReadKey(parser), node.place);
        break;
    case NAME_NODE:
    {
        const quint64 key = ReadKey(parser);
        parser.Seek(40);
        const quint64 id = parser.ReadLe64();
        parser.Skip(2);
        const quint16 size = parser.ReadLe16();
        parser.Skip(sizeof(quint32));
        this->newNames[static_cast<quint32>(key >> 32)].push_back({ static_cast<quint32>(id), parser.ReadBytes(size) });
        break;
    }
    case CUT_NODE:
    {
        const quint64 inode = parser.ReadLe32();
        parser.Seek(40);
        const quint64 oldSize = parser.ReadLe64();
        const quint64 newSize = parser.ReadLe64();
        const quint64 firstBlock = (newSize + DATA_BLOCK - 1) / DATA_BLOCK;
        const quint64 lastBlock = oldSize / DATA_BLOCK;
        if(firstBlock <= lastBlock && lastBlock <= VALUE_MASK)
        {
            erase(MakeKey(inode, DATA_KEY, static_cast<quint32>(firstBlock)), MakeKey(inode, DATA_KEY, static_cast<quint32>(lastBlock)));
        }
        break;
    }
    default:
        break; // attributes
    }
}

std::span<const NUbifsVolume::NItem> NUbifsVolume::FindItems(quint64 first, quint64 last) const
{
    const auto begin = std::ranges::lower_bound(this->items, first, {}, &NItem::key);
    const auto end = std::ranges::upper_bound(begin, this->items.end(), last, {}, &NItem::key);
    return { begin, end };
}

quint64 NUbifsVolume::GetRoot() const
{
    return ROOT;
}

QByteArray NUbifsVolume::ReadInode(quint64 id) const
{
    const quint64 key = MakeKey(id, INODE_KEY, 0);
    const std::span<const NItem> found = FindItems(key, key);
    if(found.empty())
    {
        ThrowDamaged();
    }
    const QByteArray inode = ReadNodeAt(found.front().place, INODE_NODE);
    return inode;
}

std::optional<NVolume::NNode> NUbifsVolume::ReadNode(quint64 id)
{
    NByteParser parser(ReadInode(id));
    parser.Seek(48);
    const quint64 size = parser.ReadLe64();
    parser.Seek(72);
    const qint64 seconds = static_cast<qint64>(parser.ReadLe64());
    parser.Seek(92);
    const quint32 linkCount = parser.ReadLe32();
    parser.Seek(104);
    const quint32 mode = parser.ReadLe32();
    parser.Skip(sizeof(quint32));
    const quint32 dataSize = parser.ReadLe32();
    std::optional<NVolume::NNode> node = MakeNode(mode, size, seconds, linkCount);
    if(node && node->entry.isLinkData)
    {
        parser.Seek(INODE_HEADER);
        node->entry.linkTarget = NNameDecoder::Decode(parser.ReadBytes(dataSize));
        node->entry.isLinkData = false;
        node->entry.size = 0;
        node->hasData = false;
    }
    return node;
}

std::vector<NVolume::NName> NUbifsVolume::ReadNames(quint64 id)
{
    QHash<QByteArray, quint32> names;
    std::vector<QByteArray> order;
    const auto add = [&names, &order](const QByteArray& name, quint32 child)
    {
        if(!names.contains(name))
        {
            order.push_back(name);
        }
        names.insert(name, child);
    };
    for(const NItem& item : FindItems(MakeKey(id, NAME_KEY, 0), MakeKey(id, NAME_KEY, VALUE_MASK)))
    {
        NByteParser parser(ReadNodeAt(item.place, NAME_NODE));
        parser.Seek(40);
        const quint64 child = parser.ReadLe64();
        parser.Skip(2);
        const quint16 size = parser.ReadLe16();
        parser.Skip(sizeof(quint32));
        add(parser.ReadBytes(size), static_cast<quint32>(child));
    }
    for(const NNewName& item : this->newNames.value(static_cast<quint32>(id)))
    {
        add(item.name, item.id);
    }
    std::vector<NName> result;
    for(const QByteArray& name : order)
    {
        const quint32 child = names.value(name);
        if(child != 0)
        {
            result.push_back({ child, NNameDecoder::Decode(name) });
        }
    }
    return result;
}

NSourcePtr NUbifsVolume::OpenData(quint64 id) const
{
    NByteParser inode(ReadInode(id));
    inode.Seek(48);
    const quint64 fileSize = inode.ReadLe64();
    const auto places = std::make_shared<std::vector<NPlace>>();
    std::vector<NFilePiece> pieces;
    quint64 position = 0;
    for(const NItem& item : FindItems(MakeKey(id, DATA_KEY, 0), MakeKey(id, DATA_KEY, VALUE_MASK)))
    {
        const quint64 start = (item.key & VALUE_MASK) * DATA_BLOCK;
        if(start >= fileSize)
        {
            break;
        }
        if(start < position)
        {
            ThrowDamaged();
        }
        if(start > position)
        {
            pieces.push_back({ start - position, std::nullopt, false });
            places->emplace_back();
        }
        const quint64 size = std::min(DATA_BLOCK, fileSize - start);
        pieces.push_back({ size, std::nullopt, true });
        places->push_back(item.place);
        position = start + size;
    }
    pieces.push_back({ fileSize - position, std::nullopt, false });
    NSourcePtr source = NPieceSource::Open(this->file, std::move(pieces), [this, places](size_t index)
                                           {
                                               constexpr std::array METHODS{ NBlockMethod::STORED, NBlockMethod::LZO, NBlockMethod::DEFLATE, NBlockMethod::ZSTD };
                                               const QByteArray node = ReadNodeAt(places->at(index), DATA_NODE);
                                               NByteParser parser(node);
                                               parser.Seek(40);
                                               const quint32 size = parser.ReadLe32();
                                               const quint16 method = parser.ReadLe16();
                                               parser.Seek(DATA_HEADER);
                                               if(size > DATA_BLOCK || method >= METHODS.size())
                                               {
                                                   ThrowDamaged();
                                               }
                                               std::vector<quint8> block = NBlockUnpacker::Unpack(METHODS[method], { reinterpret_cast<const quint8*>(node.constData()) + DATA_HEADER, static_cast<size_t>(parser.GetLeft()) }, size);
                                               return block;
                                           });
    return source;
}

}
