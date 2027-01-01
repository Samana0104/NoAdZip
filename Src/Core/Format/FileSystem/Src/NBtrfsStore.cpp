#include "NBtrfsStore.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NCrc32c.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER_OFFSET = 0x10000;
constexpr quint64 SUPER_SIZE = 4096;
constexpr quint8 CHUNK_ITEM = 228;
constexpr quint8 ROOT_ITEM = 132;
constexpr quint8 ROOT_PARENT = 144;
constexpr quint64 NODE_HEADER_SIZE = 101;
constexpr quint64 LEAF_ITEM_SIZE = 25;
constexpr quint64 BRANCH_SIZE = 33;
constexpr quint64 ANY = std::numeric_limits<quint64>::max();
constexpr qsizetype CACHED_NODES = 1024;
constexpr int MAX_LEVEL = 8;

[[nodiscard]] NBtrfsStore::NKey ReadKey(NByteParser& parser)
{
    NBtrfsStore::NKey key;
    key.id = parser.ReadLe64();
    key.type = parser.ReadU8();
    key.offset = parser.ReadLe64();
    return key;
}

}

NBtrfsStore::NBtrfsStore(NFileReaderPtr newFile)
    : file(std::move(newFile))
    , cache(CACHED_NODES)
{
    constexpr quint64 MAX_NODE_SIZE = 65536;
    constexpr quint64 MIN_SECTOR_SIZE = 4096;
    constexpr quint64 SYSTEM_CHUNKS = 811;
    constexpr quint64 CHUNK_HEADER_SIZE = 48;
    constexpr quint64 STRIPE_SIZE = 32;
    constexpr quint64 STRIPE_COUNT_OFFSET = 44;
    const QByteArray super = this->file->ReadBlock(SUPER_OFFSET, SUPER_SIZE);
    NByteParser parser(super);
    parser.Seek(80);
    this->mainRoot.address = parser.ReadLe64();
    NRoot chunkRoot;
    chunkRoot.address = parser.ReadLe64();
    parser.Seek(144);
    this->sectorSize = parser.ReadLe32();
    this->nodeSize = parser.ReadLe32();
    parser.Seek(160);
    const quint32 systemSize = parser.ReadLe32();
    parser.Seek(196);
    this->checksumType = parser.ReadLe16();
    this->mainRoot.level = parser.ReadU8();
    chunkRoot.level = parser.ReadU8();
    parser.Skip(1);
    this->deviceId = parser.ReadLe64();
    if(this->nodeSize < MIN_SECTOR_SIZE || this->nodeSize > MAX_NODE_SIZE || this->sectorSize < MIN_SECTOR_SIZE || this->sectorSize > MAX_NODE_SIZE || SYSTEM_CHUNKS + systemSize > SUPER_SIZE)
    {
        ThrowDamaged();
    }

    // The chunks with the list of chunks are in the superblock.
    parser.Seek(SYSTEM_CHUNKS);
    while(parser.GetPos() < SYSTEM_CHUNKS + systemSize)
    {
        const NKey key = ReadKey(parser);
        const quint64 start = parser.GetPos();
        parser.Skip(STRIPE_COUNT_OFFSET);
        const quint64 size = CHUNK_HEADER_SIZE + parser.ReadLe16() * STRIPE_SIZE;
        parser.Seek(start);
        AddChunk(key.offset, parser.ReadBytes(size));
    }
    Search(chunkRoot, {}, { ANY, std::numeric_limits<quint8>::max(), ANY }, [this](const NKey& key, const QByteArray& data)
           {
               if(key.type == CHUNK_ITEM)
               {
                   AddChunk(key.offset, data);
               }
           });
}

const NFileReaderPtr& NBtrfsStore::GetFile() const
{
    return this->file;
}

quint64 NBtrfsStore::GetSectorSize() const
{
    return this->sectorSize;
}

void NBtrfsStore::AddChunk(quint64 address, const QByteArray& item)
{
    constexpr quint64 STRIPED = 0x8 | 0x40 | 0x80 | 0x100; // RAID 0, 10, 5, and 6
    NByteParser parser(item);
    NChunk chunk;
    chunk.size = parser.ReadLe64();
    parser.Skip(2 * sizeof(quint64));
    const quint64 type = parser.ReadLe64();
    parser.Seek(44);
    const quint16 count = parser.ReadLe16();
    parser.Skip(sizeof(quint16));
    for(quint16 index = 0; index < count; index++)
    {
        const quint64 device = parser.ReadLe64();
        const quint64 offset = parser.ReadLe64();
        parser.Skip(16);
        if(device == this->deviceId)
        {
            chunk.offsets.push_back(offset);
        }
    }
    chunk.isReadable = (type & STRIPED) == 0 && !chunk.offsets.empty();
    if(chunk.size == 0 || chunk.size > ANY - address)
    {
        ThrowDamaged();
    }
    this->chunks.insert_or_assign(address, std::move(chunk));
}

std::pair<quint64, const NBtrfsStore::NChunk*> NBtrfsStore::FindChunk(quint64 address, quint64 size) const
{
    auto place = this->chunks.upper_bound(address);
    if(place == this->chunks.begin())
    {
        ThrowDamaged();
    }
    --place;
    const quint64 position = address - place->first;
    if(position >= place->second.size || size > place->second.size - position)
    {
        ThrowDamaged();
    }
    if(!place->second.isReadable)
    {
        ThrowUnsupported(QStringLiteral("Btrfs RAID"));
    }
    return { position, &place->second };
}

quint64 NBtrfsStore::GetOffset(quint64 address, quint64 size) const
{
    const auto [position, chunk] = FindChunk(address, size);
    return chunk->offsets.front() + position;
}

QByteArray NBtrfsStore::ReadNode(const NRoot& place) const
{
    {
        const std::scoped_lock lock(this->cacheMutex);
        const QByteArray* const kept = this->cache.object(place.address);
        if(kept != nullptr && IsValidNode(*kept, place))
        {
            return *kept;
        }
    }
    const auto [position, chunk] = FindChunk(place.address, this->nodeSize);
    for(const quint64 offset : chunk->offsets)
    {
        const QByteArray node = this->file->Peek(offset + position, this->nodeSize);
        if(!IsValidNode(node, place))
        {
            continue; // the next copy may be good
        }
        constexpr qsizetype CHECKSUM_SIZE = 32;
        constexpr quint16 CRC_32C = 0;
        if(this->checksumType == CRC_32C && !IS_FUZZING && NCrc32c::Get(node.sliced(CHECKSUM_SIZE)) != qFromLittleEndian<quint32>(node.constData()))
        {
            continue;
        }
        const std::scoped_lock lock(this->cacheMutex);
        this->cache.insert(place.address, new QByteArray(node)); // the cache takes it
        return node;
    }
    ThrowDamaged();
}

bool NBtrfsStore::IsValidNode(const QByteArray& node, const NRoot& place) const
{
    constexpr qsizetype ADDRESS_OFFSET = 48;
    constexpr qsizetype COUNT_OFFSET = 96;
    constexpr qsizetype LEVEL_OFFSET = 100;
    if(static_cast<quint64>(node.size()) != this->nodeSize || qFromLittleEndian<quint64>(node.constData() + ADDRESS_OFFSET) != place.address || node.at(LEVEL_OFFSET) != place.level)
    {
        return false;
    }
    const quint64 count = qFromLittleEndian<quint32>(node.constData() + COUNT_OFFSET);
    return count <= (this->nodeSize - NODE_HEADER_SIZE) / (place.level == 0 ? LEAF_ITEM_SIZE : BRANCH_SIZE);
}

void NBtrfsStore::Search(const NRoot& root, const NKey& first, const NKey& last, const NVisit& visit) const
{
    if(root.level > MAX_LEVEL || root.level < 0)
    {
        ThrowDamaged();
    }
    const QByteArray node = ReadNode(root);
    const quint32 count = qFromLittleEndian<quint32>(node.constData() + 96);
    const quint64 itemSize = root.level == 0 ? LEAF_ITEM_SIZE : BRANCH_SIZE;
    NByteParser parser(node);
    const auto keyAt = [&parser, itemSize](quint64 index)
    {
        parser.Seek(NODE_HEADER_SIZE + index * itemSize);
        const NKey key = ReadKey(parser);
        return key;
    };
    // Finds the first item that is not below first. In a branch, the one before it can still have such items.
    quint32 low = 0;
    quint32 high = count;
    while(low < high)
    {
        const quint32 middle = (low + high) / 2;
        if(keyAt(middle) < first)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    low -= root.level > 0 && low > 0 ? 1 : 0;
    for(quint32 index = low; index < count; index++)
    {
        const NKey key = keyAt(index);
        if(key > last)
        {
            break;
        }
        if(root.level > 0)
        {
            const quint64 address = parser.ReadLe64();
            Search({ address, root.level - 1 }, first, last, visit);
            continue;
        }
        const quint64 offset = NODE_HEADER_SIZE + parser.ReadLe32();
        const quint32 size = parser.ReadLe32();
        parser.Seek(offset);
        visit(key, parser.ReadBytes(size));
    }
}

QByteArray NBtrfsStore::Find(const NRoot& root, const NKey& key) const
{
    QByteArray found;
    Search(root, key, key, [&found](const NKey&, const QByteArray& data)
           {
               found = data;
           });
    return found;
}

std::optional<NBtrfsStore::NRoot> NBtrfsStore::FindRoot(quint64 id) const
{
    constexpr quint64 ADDRESS_OFFSET = 176;
    constexpr quint64 LEVEL_OFFSET = 238;
    std::optional<NRoot> root;
    Search(this->mainRoot, { id, ROOT_ITEM, 0 }, { id, ROOT_ITEM, ANY }, [&root](const NKey&, const QByteArray& data)
           {
               NByteParser parser(data);
               NRoot found;
               parser.Seek(ADDRESS_OFFSET);
               found.address = parser.ReadLe64();
               parser.Seek(LEVEL_OFFSET);
               found.level = parser.ReadU8();
               root = found;
           });
    return root;
}

bool NBtrfsStore::IsChildRoot(quint64 parentId, quint64 id) const
{
    const bool isChild = !Find(this->mainRoot, { id, ROOT_PARENT, parentId }).isEmpty();
    return isChild;
}

}
