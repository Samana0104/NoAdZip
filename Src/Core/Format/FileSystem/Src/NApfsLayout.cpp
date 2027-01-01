#include "NApfsLayout.h"

#include <QUuid>

#include "NByteBuilder.h"
#include "NDefine.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_SIZE = NApfsObject::BLOCK_SIZE;
constexpr quint64 BLOCKS_PER_CHUNK = BLOCK_SIZE * 8;
constexpr quint64 CHUNKS_PER_LIST = 126;
constexpr quint64 LISTS_PER_BLOCK = 507; // more of them need another level
constexpr quint64 POOL_MAP_COPIES = 16;
constexpr quint64 MAX_VOLUMES = 100;
constexpr quint8 KIND_EXTENT_OWNER = 2;
constexpr quint8 KIND_FILE = 3;
constexpr quint8 KIND_ATTRIBUTE = 4;
constexpr quint8 KIND_STREAM = 6;
constexpr quint8 KIND_EXTENT = 8;
constexpr quint8 KIND_NAME = 9;
constexpr int KIND_SHIFT = 60;
constexpr quint16 MODE_FOLDER = 0040755;
constexpr quint16 MODE_FILE = 0100644;
constexpr quint16 MODE_PROGRAM = 0100755;
constexpr quint16 MODE_LINK = 0120755;
constexpr quint32 UNKNOWN_USER = 99; // stands for the one who looks at it

[[nodiscard]] quint64 ToNanoseconds(const QDateTime& time)
{
    constexpr qint64 NANOSECONDS_PER_MS = 1000 * 1000;
    return static_cast<quint64>(time.toMSecsSinceEpoch() * NANOSECONDS_PER_MS);
}

void AddZeros(NByteBuilder& out, size_t count)
{
    out.AddBytes(QByteArray(static_cast<qsizetype>(count), '\0'));
}

}

NApfsLayout::NApfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size)
    : tree(items)
    , wantedSize(size)
    , now(ToNanoseconds(QDateTime::currentDateTimeUtc()))
    , containerId(QUuid::createUuid().toRfc4122())
    , volumeId(QUuid::createUuid().toRfc4122())
{
    constexpr qsizetype MAX_NAME_SIZE = 85; // at most 3 bytes for each letter
    this->volumeName = (volumeName.isEmpty() ? QString(APP_NAME) : volumeName.left(MAX_NAME_SIZE)).toUtf8();
    MakeVolume(0); // only to learn its size, which does not depend on the place
    Measure(this->nextBlock);
    MakeVolume(this->places.volume);
    MakeLayout();
}

const NPackLayout& NApfsLayout::GetLayout() const
{
    return this->layout;
}

quint64 NApfsLayout::GetBlockCount(quint64 size)
{
    return (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
}

// The names in a folder are sorted by this: CRC-32C of their letters in UTF-32, without the inversion at the end
quint32 NApfsLayout::GetNameHash(const QByteArray& name)
{
    constexpr quint32 POLYNOMIAL = 0x82F63B78;
    constexpr quint32 MASK = 0x3FFFFF;
    constexpr int BITS = 32;
    quint32 hash = 0xFFFFFFFF;
    const QList<uint> letters = QString::fromUtf8(name).normalized(QString::NormalizationForm_D, QChar::Unicode_9_0).toUcs4();
    for(const uint letter : letters)
    {
        hash ^= letter;
        for(int bit = 0; bit < BITS; bit++)
        {
            hash = hash >> 1 ^ ((hash & 1) != 0 ? POLYNOMIAL : 0);
        }
    }
    return hash & MASK;
}

void NApfsLayout::AddRecord(quint64 id, quint8 kind, const NBytes& keyRest, const NBytes& value, quint64 number, const QByteArray& name)
{
    NByteBuilder key;
    key.AddLe(id | quint64{ kind } << KIND_SHIFT);
    key.AddBytes(keyRest);
    this->records.push_back({ id, kind, number, name, { key.GetBytes(), value } });
}

// kind: as in the field d_type of Unix
void NApfsLayout::AddName(quint64 parent, quint64 number, const QByteArray& name, quint16 kind, quint64 time)
{
    constexpr int HASH_SHIFT = 10;
    const quint32 sizeAndHash = GetNameHash(name) << HASH_SHIFT | static_cast<quint32>(name.size() + 1);
    NByteBuilder key;
    key.AddLe(sizeAndHash);
    key.AddBytes(name);
    key.AddU8(0);
    NByteBuilder value;
    value.AddLe(number);
    value.AddLe(time);
    value.AddLe(kind);
    AddRecord(parent, KIND_NAME, key.GetBytes(), value.GetBytes(), sizeAndHash, name);
}

// count: of the children or names. size: only for files with data
void NApfsLayout::AddNode(quint64 number, quint64 parent, const QByteArray& name, quint16 mode, quint32 count, quint64 time, std::optional<quint64> size)
{
    constexpr quint64 HAS_NO_RESOURCES = 0x8000;
    constexpr quint8 FIELD_NAME = 4;
    constexpr quint8 FIELD_STREAM = 8;
    constexpr quint8 DO_NOT_COPY = 0x02;
    constexpr quint8 IS_OF_SYSTEM = 0x20;
    constexpr quint16 STREAM_SIZE = 40;
    constexpr size_t ALIGNMENT = 8;
    constexpr int TIME_COUNT = 4;
    NByteBuilder fields;
    fields.AddBytes(name);
    fields.AddU8(0);
    const quint16 nameSize = static_cast<quint16>(fields.GetBytes().size());
    fields.Pad(ALIGNMENT);
    if(size)
    {
        fields.AddLe(*size);
        fields.AddLe(GetBlockCount(*size) * BLOCK_SIZE);
        fields.AddLe(quint64{ 0 }); // the key
        fields.AddLe(*size);        // written so far
        fields.AddLe(quint64{ 0 }); // read so far
    }

    NByteBuilder out;
    out.AddLe(parent);
    out.AddLe(number);
    for(int index = 0; index < TIME_COUNT; index++)
    {
        out.AddLe(time);
    }
    out.AddLe(HAS_NO_RESOURCES);
    out.AddLe(count);
    out.AddLe(quint32{ 0 }); // the class of protection
    out.AddLe(quint32{ 1 }); // how often it was written
    out.AddLe(quint32{ 0 });
    out.AddLe(UNKNOWN_USER);
    out.AddLe(UNKNOWN_USER);
    out.AddLe(mode);
    out.AddLe(quint16{ 0 });
    out.AddLe(quint64{ 0 }); // the size of packed files
    out.AddLe(static_cast<quint16>(size ? 2 : 1));
    out.AddLe(static_cast<quint16>(fields.GetBytes().size()));
    out.AddU8(FIELD_NAME);
    out.AddU8(DO_NOT_COPY);
    out.AddLe(nameSize);
    if(size)
    {
        out.AddU8(FIELD_STREAM);
        out.AddU8(IS_OF_SYSTEM);
        out.AddLe(STREAM_SIZE);
    }
    out.AddBytes(fields.GetBytes());
    AddRecord(number, KIND_FILE, {}, out.GetBytes());
}

void NApfsLayout::AddFolder(quint64 number, quint64 parent, const QByteArray& name, quint64 childCount, quint64 time)
{
    constexpr quint16 IS_FOLDER = 4;
    AddNode(number, parent, name, MODE_FOLDER, static_cast<quint32>(childCount), time, std::nullopt);
    AddName(parent, number, name, IS_FOLDER, time);
}

void NApfsLayout::AddFile(const NPackNode& node, quint64 number, quint64 parent)
{
    constexpr quint16 IS_FILE = 8;
    constexpr quint16 IS_LINK = 10;
    constexpr qsizetype MAX_NAME_SIZE = 255;
    const NPackItem& item = *node.item;
    const QByteArray name = node.name.toUtf8();
    const quint64 time = item.modified.isValid() ? ToNanoseconds(item.modified) : this->now;
    if(node.name.size() > MAX_NAME_SIZE)
    {
        ThrowUnsupported(item.path);
    }
    if(node.IsDirectory())
    {
        AddFolder(number, parent, name, node.children.size(), time);
        return;
    }
    if(item.IsLink())
    {
        constexpr quint16 FLAGS = 0x6; // in the record itself, and made by the file system
        constexpr qsizetype MAX_TARGET_SIZE = 1023;
        const QByteArray attribute("com.apple.fs.symlink");
        const QByteArray target = item.linkTarget.toUtf8();
        if(target.size() > MAX_TARGET_SIZE)
        {
            ThrowUnsupported(item.path);
        }
        NByteBuilder key;
        key.AddLe(static_cast<quint16>(attribute.size() + 1));
        key.AddBytes(attribute);
        key.AddU8(0);
        NByteBuilder value;
        value.AddLe(FLAGS);
        value.AddLe(static_cast<quint16>(target.size() + 1));
        value.AddBytes(target);
        value.AddU8(0);
        AddNode(number, parent, name, MODE_LINK, 1, time, std::nullopt);
        AddName(parent, number, name, IS_LINK, time);
        AddRecord(number, KIND_ATTRIBUTE, key.GetBytes(), value.GetBytes(), 0, attribute);
        return;
    }

    const quint64 size = NPackInput::GetSize(item);
    AddNode(number, parent, name, item.isExecutable ? MODE_PROGRAM : MODE_FILE, 1, time, size > 0 ? std::optional(size) : std::nullopt);
    AddName(parent, number, name, IS_FILE, time);
    if(size > 0)
    {
        constexpr quint64 IS_NEW = 1;
        const quint64 blockCount = GetBlockCount(size);
        NByteBuilder owners;
        owners.AddLe(quint32{ 1 });
        AddRecord(number, KIND_STREAM, {}, owners.GetBytes());

        NByteBuilder position;
        position.AddLe(quint64{ 0 });
        NByteBuilder extent;
        extent.AddLe(blockCount * BLOCK_SIZE);
        extent.AddLe(this->nextBlock);
        extent.AddLe(quint64{ 0 }); // the key
        AddRecord(number, KIND_EXTENT, position.GetBytes(), extent.GetBytes());

        NByteBuilder place;
        place.AddLe(this->nextBlock | quint64{ KIND_EXTENT_OWNER } << KIND_SHIFT);
        NByteBuilder owner;
        owner.AddLe(blockCount | IS_NEW << KIND_SHIFT);
        owner.AddLe(number);
        owner.AddLe(quint32{ 1 });
        this->extents.push_back({ place.GetBytes(), owner.GetBytes() });

        this->parts.push_back({ {}, &item });
        this->nextBlock += blockCount;
    }
}

// Returns the block of the root.
quint64 NApfsLayout::AddTree(std::vector<NApfsTree::NRecord> treeRecords, quint32 content)
{
    constexpr quint32 MAP_ENTRY_SIZE = 16;
    const quint32 fixedSize = content == NApfsObject::OBJECT_MAP ? MAP_ENTRY_SIZE : 0;
    const std::vector<NApfsTree::NNode> nodes = NApfsTree::Make(std::move(treeRecords), { content, NApfsObject::PHYSICAL, fixedSize, fixedSize }, [this]
                                                                {
                                                                    return this->nextBlock++;
                                                                });
    for(const NApfsTree::NNode& node : nodes)
    {
        this->parts.push_back({ node.block });
    }
    return nodes.back().id;
}

// objects: the numbers and their blocks
quint64 NApfsLayout::AddObjectMap(const std::vector<std::pair<quint64, quint64>>& objects, bool isOfContainer)
{
    constexpr quint32 IS_MANAGED_BY_HAND = 1;
    constexpr quint32 TREE_KIND = NApfsObject::PHYSICAL | NApfsObject::TREE_ROOT;
    constexpr size_t SNAPSHOT_FIELDS_SIZE = 32;
    std::vector<NApfsTree::NRecord> entries;
    for(const auto& [id, block] : objects)
    {
        NByteBuilder key;
        key.AddLe(id);
        key.AddLe(NApfsObject::TRANSACTION);
        NByteBuilder value;
        value.AddLe(quint32{ 0 });
        value.AddLe(static_cast<quint32>(BLOCK_SIZE));
        value.AddLe(block);
        entries.push_back({ key.GetBytes(), value.GetBytes() });
    }
    const quint64 root = AddTree(std::move(entries), NApfsObject::OBJECT_MAP);
    NByteBuilder out;
    out.AddLe(isOfContainer ? IS_MANAGED_BY_HAND : 0);
    out.AddLe(quint32{ 0 }); // the number of snapshots
    out.AddLe(TREE_KIND);
    out.AddLe(TREE_KIND);
    out.AddLe(root);
    AddZeros(out, SNAPSHOT_FIELDS_SIZE);
    const quint64 block = this->nextBlock++;
    this->parts.push_back({ NApfsObject::Make(block, NApfsObject::PHYSICAL | NApfsObject::OBJECT_MAP, 0, out.GetBytes()) });
    return block;
}

// start: the first block that is free for the volume
void NApfsLayout::MakeVolume(quint64 start)
{
    this->records.clear();
    this->extents.clear();
    this->parts.clear();
    this->nextBlock = start;
    this->nextId = FIRST_ID;
    const auto getNumber = [](const NPackNode& node)
    {
        return node.parent ? FIRST_FILE + node.index - 1 : quint64{ ROOT };
    };
    AddFolder(ROOT, PARENT_OF_ROOT, QByteArrayLiteral("root"), this->tree.GetRoot().children.size(), this->now);
    AddFolder(PRIVATE_FOLDER, PARENT_OF_ROOT, QByteArrayLiteral("private-dir"), 0, this->now);
    for(const auto& node : this->tree.GetNodes())
    {
        if(node->parent)
        {
            AddFile(*node, getNumber(*node), getNumber(*node->parent));
        }
    }
    std::ranges::sort(this->records, {}, [](const NFileRecord& record)
                      {
                          return std::tie(record.id, record.kind, record.number, record.name);
                      });
    std::vector<NApfsTree::NRecord> fileRecords;
    fileRecords.reserve(this->records.size());
    for(NFileRecord& record : this->records)
    {
        fileRecords.push_back(std::move(record.record));
    }

    std::vector<std::pair<quint64, quint64>> objects;
    const std::vector<NApfsTree::NNode> nodes = NApfsTree::Make(std::move(fileRecords), { NApfsObject::FILE_TREE, NApfsObject::VIRTUAL }, [this]
                                                                {
                                                                    return this->nextId++;
                                                                });
    for(const NApfsTree::NNode& node : nodes)
    {
        objects.emplace_back(node.id, this->nextBlock++);
        this->parts.push_back({ node.block });
    }
    const quint64 extentTree = AddTree(this->extents, NApfsObject::EXTENT_TREE);
    const quint64 snapshotTree = AddTree({}, NApfsObject::SNAPSHOT_TREE);
    const quint64 objectMap = AddObjectMap(objects, false);
    const quint64 volume = this->nextBlock++;
    this->parts.push_back({ MakeVolumeHeader(objectMap, extentTree, snapshotTree, volume - start) });
    this->containerMap = AddObjectMap({ { VOLUME_ID, volume } }, true);
}

NApfsLayout::NBytes NApfsLayout::MakeVolumeHeader(quint64 objectMap, quint64 extentTree, quint64 snapshotTree, quint64 blockCount) const
{
    constexpr quint32 MAGIC = 0x42535041; // "APSB"
    constexpr quint64 HAS_LINK_MAPS = 2;
    constexpr quint64 IGNORES_NORMALIZATION = 8;
    constexpr quint64 IS_NOT_ENCRYPTED = 1;
    constexpr quint16 KEY_VERSION = 5;
    constexpr quint32 KEY_CLASS = 6;
    constexpr quint32 FIRST_DOCUMENT = 3;
    constexpr quint32 TREE_KIND = NApfsObject::PHYSICAL | NApfsObject::TREE_ROOT;
    constexpr qsizetype PROGRAM_NAME_SIZE = 32;
    constexpr size_t CHANGES_SIZE = 8 * 48; // the programs that changed the volume
    constexpr qsizetype NAME_SIZE = 256;
    constexpr size_t REST_SIZE = 80;
    quint64 fileCount = 0;
    quint64 folderCount = 0;
    quint64 linkCount = 0;
    for(const auto& node : this->tree.GetNodes())
    {
        if(node->parent)
        {
            const bool isLink = node->item->IsLink();
            folderCount += node->IsDirectory() ? 1 : 0;
            linkCount += !node->IsDirectory() && isLink ? 1 : 0;
            fileCount += !node->IsDirectory() && !isLink ? 1 : 0;
        }
    }

    NByteBuilder out;
    out.AddLe(MAGIC);
    out.AddLe(quint32{ 0 }); // the first volume
    out.AddLe(HAS_LINK_MAPS);
    out.AddLe(quint64{ 0 });
    out.AddLe(IGNORES_NORMALIZATION);
    out.AddLe(quint64{ 0 }); // when it was removed
    out.AddLe(quint64{ 0 }); // reserved blocks
    out.AddLe(quint64{ 0 }); // the most blocks it may use
    out.AddLe(blockCount);
    out.AddLe(KEY_VERSION);
    out.AddLe(quint16{ 0 });
    out.AddLe(quint32{ 0 });
    out.AddLe(KEY_CLASS);
    out.AddLe(quint32{ 0 });
    out.AddLe(quint16{ 1 });
    out.AddLe(quint16{ 0 });
    out.AddLe(NApfsObject::VIRTUAL | NApfsObject::TREE_ROOT);
    out.AddLe(TREE_KIND);
    out.AddLe(TREE_KIND);
    out.AddLe(objectMap);
    out.AddLe(this->nextId - 1); // the root of the files is the last object
    out.AddLe(extentTree);
    out.AddLe(snapshotTree);
    out.AddLe(quint64{ 0 }); // the snapshot to go back to
    out.AddLe(quint64{ 0 });
    out.AddLe(quint64{ FIRST_FILE } + this->tree.GetNodes().size() - 1);
    out.AddLe(fileCount);
    out.AddLe(folderCount);
    out.AddLe(linkCount);
    out.AddLe(quint64{ 0 }); // other files
    out.AddLe(quint64{ 0 }); // snapshots
    out.AddLe(blockCount);   // used ever
    out.AddLe(quint64{ 0 }); // freed ever
    out.AddBytes(this->volumeId);
    out.AddLe(this->now);
    out.AddLe(IS_NOT_ENCRYPTED);
    out.AddBytes(NPackField::Pad(QByteArray(APP_NAME.data(), APP_NAME.size()), PROGRAM_NAME_SIZE));
    out.AddLe(this->now);
    out.AddLe(NApfsObject::TRANSACTION);
    AddZeros(out, CHANGES_SIZE);
    out.AddBytes(NPackField::Pad(this->volumeName, NAME_SIZE));
    out.AddLe(FIRST_DOCUMENT);
    AddZeros(out, REST_SIZE);
    return NApfsObject::Make(VOLUME_ID, NApfsObject::VIRTUAL | NApfsObject::VOLUME, 0, out.GetBytes());
}

// How many blocks the lists of freed blocks may have. macOS wants exactly these numbers.
quint64 NApfsLayout::GetPoolQueueLimit() const
{
    constexpr quint64 CHUNKS_PER_NODE = 1127;
    constexpr quint64 FIRST_CHUNKS = 751;
    const quint64 limit = 3 * (this->places.chunkCount + FIRST_CHUNKS) / CHUNKS_PER_NODE - 1;
    return limit == 2 ? 3 : limit;
}

quint64 NApfsLayout::GetMainQueueLimit() const
{
    constexpr quint64 MEDIUM = 1ULL << 18; // 1 GB
    constexpr quint64 LARGE = 1ULL << 20;
    constexpr quint64 SMALL_STEP = 4544;
    constexpr quint64 MEDIUM_STEP = SMALL_STEP / 2;
    constexpr quint64 MEDIUM_START = 261281;
    constexpr quint64 MEDIUM_LIMIT = 116;
    constexpr quint64 MAX_LIMIT = 512;
    const quint64 total = this->places.total;
    quint64 limit = MAX_LIMIT;
    if(total < MEDIUM)
    {
        limit = 1 + (total - 1) / SMALL_STEP;
    }
    else if(total < LARGE)
    {
        limit = MEDIUM_LIMIT + (total - MEDIUM_START) / MEDIUM_STEP;
    }
    return limit == 2 ? 3 : limit;
}

// volumeSize: in blocks
void NApfsLayout::Measure(quint64 volumeSize)
{
    constexpr quint64 FREE_SHARE = 32; // one of so many blocks stays free
    constexpr quint64 MIN_FREE_BLOCKS = 256;
    constexpr quint64 CHECKPOINTS_KEPT = 4;
    constexpr quint64 OBJECTS_OF_VOLUME = 4;
    constexpr quint64 MIN_DATA_COUNT = 52;
    constexpr quint64 MIN_CHECKPOINT_COUNT = 8;
    constexpr quint64 CHECKPOINT_SHARE = 16;
    constexpr quint64 POOL_COPIES = 3;
    constexpr quint64 MAX_TOTAL = LISTS_PER_BLOCK * CHUNKS_PER_LIST * BLOCKS_PER_CHUNK;
    const quint64 wanted = this->wantedSize / BLOCK_SIZE;
    const quint64 free = volumeSize / FREE_SHARE + MIN_FREE_BLOCKS;
    NPlaces& out = this->places;
    quint64 needed = volumeSize + free;
    // The parts in front of the volume grow with the container, so this takes a few rounds.
    while(out.total < std::max(needed, wanted))
    {
        out.total = std::max(needed, wanted);
        if(out.total > MAX_TOTAL)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        out.chunkCount = (out.total + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK;
        out.chunkListCount = (out.chunkCount + CHUNKS_PER_LIST - 1) / CHUNKS_PER_LIST;
        out.poolCount = (out.chunkCount + out.chunkListCount) * POOL_COPIES;
        out.poolMapSize = (out.poolCount + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK;
        out.managerSize = MakeManager().size() / BLOCK_SIZE;
        out.checkpoints = 1;
        out.dataCount = std::max(MIN_DATA_COUNT, CHECKPOINTS_KEPT * (out.managerSize + 1 + GetPoolQueueLimit() + GetMainQueueLimit() + OBJECTS_OF_VOLUME));
        out.checkpointCount = std::max(MIN_CHECKPOINT_COUNT, out.dataCount / CHECKPOINT_SHARE);
        out.data = out.checkpoints + out.checkpointCount;
        out.poolMaps = out.data + out.dataCount;
        out.pool = out.poolMaps + out.poolMapSize * POOL_MAP_COPIES;
        out.volume = out.pool + out.poolCount;
        needed = out.volume + volumeSize + free;
    }
}

NApfsLayout::NBytes NApfsLayout::MakeManager() const
{
    constexpr quint32 HAS_VERSION = 1;
    constexpr quint32 VERSION = 1;
    constexpr quint32 STRUCT_SIZE = 2520;
    constexpr size_t ZONES_SIZE = 2176;
    constexpr size_t DEVICE_SIZE = 48;
    constexpr size_t QUEUE_SIZE = 40;
    constexpr size_t ALIGNMENT = 8;
    constexpr quint16 NOWHERE = 0xFFFF;
    const quint64 mapCount = this->places.poolMapSize * POOL_MAP_COPIES;
    const quint64 mapList = STRUCT_SIZE + this->places.poolMapSize * sizeof(quint64);
    const quint64 freeList = mapList + (this->places.poolMapSize * sizeof(quint16) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    const quint64 chunkLists = freeList + (mapCount * sizeof(quint16) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;

    NByteBuilder out;
    out.AddLe(static_cast<quint32>(BLOCK_SIZE));
    out.AddLe(static_cast<quint32>(BLOCKS_PER_CHUNK));
    out.AddLe(static_cast<quint32>(CHUNKS_PER_LIST));
    out.AddLe(static_cast<quint32>(LISTS_PER_BLOCK));
    out.AddLe(this->places.total);
    out.AddLe(this->places.chunkCount);
    out.AddLe(static_cast<quint32>(this->places.chunkListCount));
    out.AddLe(quint32{ 0 });
    out.AddLe(this->places.total - std::min(this->nextBlock, this->places.total)); // free blocks
    out.AddLe(static_cast<quint32>(chunkLists));
    out.Pad(ALIGNMENT);
    out.AddLe(quint64{ 0 });
    // A second disk, which is not there
    NByteBuilder second;
    AddZeros(second, 4 * sizeof(quint64));
    second.AddLe(static_cast<quint32>(chunkLists + this->places.chunkListCount * sizeof(quint64)));
    second.Pad(DEVICE_SIZE);
    out.AddBytes(second.GetBytes());
    out.AddLe(HAS_VERSION);
    out.AddLe(static_cast<quint32>(POOL_MAP_COPIES));
    out.AddLe(this->places.poolCount);
    out.AddLe(static_cast<quint32>(this->places.poolMapSize));
    out.AddLe(static_cast<quint32>(mapCount));
    out.AddLe(this->places.poolMaps);
    out.AddLe(this->places.pool);
    out.AddLe(quint64{ 0 }); // reserved blocks
    out.AddLe(quint64{ 0 });
    for(const auto& [id, limit] : { std::pair{ quint64{ POOL_QUEUE_ID }, GetPoolQueueLimit() }, std::pair{ quint64{ MAIN_QUEUE_ID }, GetMainQueueLimit() } })
    {
        NByteBuilder queue;
        queue.AddLe(quint64{ 0 });
        queue.AddLe(id);
        queue.AddLe(quint64{ 0 });
        queue.AddLe(static_cast<quint16>(limit));
        queue.Pad(QUEUE_SIZE);
        out.AddBytes(queue.GetBytes());
    }
    AddZeros(out, QUEUE_SIZE);
    out.AddLe(static_cast<quint16>(this->places.poolMapSize)); // the first and the last free bitmap of the pool
    out.AddLe(static_cast<quint16>(mapCount - 1));
    out.AddLe(STRUCT_SIZE);
    out.AddLe(static_cast<quint32>(mapList));
    out.AddLe(static_cast<quint32>(freeList));
    out.AddLe(VERSION);
    out.AddLe(STRUCT_SIZE);
    AddZeros(out, ZONES_SIZE);
    for(quint64 index = 0; index < this->places.poolMapSize; index++)
    {
        out.AddLe(NApfsObject::TRANSACTION);
    }
    for(quint64 index = 0; index < this->places.poolMapSize; index++)
    {
        out.AddLe(static_cast<quint16>(index));
    }
    out.Pad(ALIGNMENT);
    for(quint64 index = 0; index < mapCount; index++)
    {
        const bool hasNext = index >= this->places.poolMapSize && index + 1 < mapCount;
        out.AddLe(hasNext ? static_cast<quint16>(index + 1) : NOWHERE);
    }
    out.Pad(ALIGNMENT);
    for(quint64 index = 0; index < this->places.chunkListCount; index++)
    {
        out.AddLe(this->places.pool + index);
    }
    return NApfsObject::Make(MANAGER_ID, NApfsObject::EPHEMERAL | NApfsObject::SPACE_MANAGER, 0, out.GetBytes());
}

// The blocks that are in use: everything up to the end of the volume
void NApfsLayout::AddPool()
{
    const auto addBitmap = [this](quint64 usedCount, quint64 blockCount)
    {
        NBytes bitmap(static_cast<size_t>(blockCount * BLOCK_SIZE));
        for(quint64 bit = 0; bit < usedCount; bit++)
        {
            bitmap[static_cast<size_t>(bit / 8)] |= static_cast<quint8>(1 << bit % 8);
        }
        this->layout.AddData(bitmap);
    };
    const quint64 usedChunks = (this->nextBlock + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK;
    const quint64 bitmaps = this->places.pool + this->places.chunkListCount;
    addBitmap(this->places.chunkListCount + usedChunks, this->places.poolMapSize);
    this->layout.AddZeros(this->places.poolMapSize * (POOL_MAP_COPIES - 1) * BLOCK_SIZE);

    const auto getUsed = [this](quint64 chunk)
    {
        return std::min(this->nextBlock - std::min(this->nextBlock, chunk * BLOCKS_PER_CHUNK), BLOCKS_PER_CHUNK);
    };
    for(quint64 list = 0; list < this->places.chunkListCount; list++)
    {
        const quint64 first = list * CHUNKS_PER_LIST;
        const quint64 count = std::min(CHUNKS_PER_LIST, this->places.chunkCount - first);
        NByteBuilder out;
        out.AddLe(static_cast<quint32>(list));
        out.AddLe(static_cast<quint32>(count));
        for(quint64 chunk = first; chunk < first + count; chunk++)
        {
            const quint64 start = chunk * BLOCKS_PER_CHUNK;
            const quint64 size = std::min(BLOCKS_PER_CHUNK, this->places.total - start);
            const quint64 used = getUsed(chunk);
            out.AddLe(NApfsObject::TRANSACTION);
            out.AddLe(start);
            out.AddLe(static_cast<quint32>(size));
            out.AddLe(static_cast<quint32>(size - used));
            out.AddLe(used > 0 ? bitmaps + chunk : 0);
        }
        this->layout.AddData(NApfsObject::Make(this->places.pool + list, NApfsObject::PHYSICAL | NApfsObject::CHUNK_LIST, 0, out.GetBytes()));
    }
    for(quint64 chunk = 0; chunk < usedChunks; chunk++)
    {
        addBitmap(getUsed(chunk), 1);
    }
}

// An empty list of freed blocks
NApfsLayout::NBytes NApfsLayout::MakeQueue(quint64 id)
{
    constexpr quint32 KEY_SIZE = 16;
    constexpr quint32 VALUE_SIZE = 8;
    const std::vector<NApfsTree::NNode> nodes = NApfsTree::Make({}, { NApfsObject::FREE_QUEUE, NApfsObject::EPHEMERAL, KEY_SIZE, VALUE_SIZE, true }, [id]
                                                                {
                                                                    return id;
                                                                });
    return nodes.front().block;
}

// The reaper removes large things step by step. It has nothing to do yet.
NApfsLayout::NBytes NApfsLayout::MakeReaper()
{
    constexpr quint32 FLAGS = 1;
    constexpr size_t LIST_FIELDS_SIZE = 24;
    constexpr size_t CURRENT_FIELDS_SIZE = 40;
    constexpr quint32 BUFFER_POS = 112;
    NByteBuilder out;
    out.AddLe(quint64{ 1 }); // the next number
    AddZeros(out, LIST_FIELDS_SIZE);
    out.AddLe(FLAGS);
    AddZeros(out, CURRENT_FIELDS_SIZE);
    out.AddLe(static_cast<quint32>(BLOCK_SIZE) - BUFFER_POS);
    return NApfsObject::Make(REAPER_ID, NApfsObject::EPHEMERAL | NApfsObject::REAPER, 0, out.GetBytes());
}

// Where the objects of the checkpoint are
NApfsLayout::NBytes NApfsLayout::MakeCheckpointMap() const
{
    constexpr quint32 IS_LAST = 1;
    struct NObject
    {
        quint64 id;
        quint32 type;
        quint32 subtype;
        quint64 size;
    };
    const std::array objects{
        NObject{ MANAGER_ID, NApfsObject::SPACE_MANAGER, 0, this->places.managerSize },
        NObject{ REAPER_ID, NApfsObject::REAPER, 0, 1 },
        NObject{ POOL_QUEUE_ID, NApfsObject::TREE_ROOT, NApfsObject::FREE_QUEUE, 1 },
        NObject{ MAIN_QUEUE_ID, NApfsObject::TREE_ROOT, NApfsObject::FREE_QUEUE, 1 },
    };
    NByteBuilder out;
    out.AddLe(IS_LAST);
    out.AddLe(static_cast<quint32>(objects.size()));
    quint64 block = this->places.data;
    for(const NObject& object : objects)
    {
        out.AddLe(NApfsObject::EPHEMERAL | object.type);
        out.AddLe(object.subtype);
        out.AddLe(static_cast<quint32>(object.size * BLOCK_SIZE));
        out.AddLe(quint32{ 0 });
        out.AddLe(quint64{ 0 }); // the volume
        out.AddLe(object.id);
        out.AddLe(block);
        block += object.size;
    }
    return NApfsObject::Make(this->places.checkpoints, NApfsObject::PHYSICAL | NApfsObject::CHECKPOINT_MAP, 0, out.GetBytes());
}

NApfsLayout::NBytes NApfsLayout::MakeContainerHeader() const
{
    constexpr quint32 MAGIC = 0x4253584E; // "NXSB"
    constexpr quint64 IS_VERSION_2 = 2;
    constexpr quint32 CHECKPOINT_SIZE = 2; // the map and this header
    constexpr quint64 BLOCKS_PER_VOLUME = 512 * 1024 * 1024 / BLOCK_SIZE;
    constexpr size_t COUNTERS_POS = 984;
    constexpr size_t OBJECT_LIMITS_POS = 1312;
    constexpr quint64 SMALL_CONTAINER = 128 * 1024 * 1024 / BLOCK_SIZE;
    constexpr quint64 LIMIT_VERSION = 1;
    constexpr quint64 OBJECTS_PER_VOLUME = 4;
    constexpr quint64 MIN_OBJECT_BLOCKS = 8;
    constexpr int OBJECTS_SHIFT = 16;
    constexpr int BLOCKS_SHIFT = 32;
    const quint32 objectSize = static_cast<quint32>(this->places.managerSize + 3);
    NByteBuilder out;
    out.AddLe(MAGIC);
    out.AddLe(static_cast<quint32>(BLOCK_SIZE));
    out.AddLe(this->places.total);
    out.AddLe(quint64{ 0 });
    out.AddLe(quint64{ 0 });
    out.AddLe(IS_VERSION_2);
    out.AddBytes(this->containerId);
    out.AddLe(this->nextId);
    out.AddLe(NApfsObject::TRANSACTION + 1);
    out.AddLe(static_cast<quint32>(this->places.checkpointCount));
    out.AddLe(static_cast<quint32>(this->places.dataCount));
    out.AddLe(this->places.checkpoints);
    out.AddLe(this->places.data);
    out.AddLe(CHECKPOINT_SIZE); // where the next checkpoint goes
    out.AddLe(objectSize);
    out.AddLe(quint32{ 0 }); // where this one is
    out.AddLe(CHECKPOINT_SIZE);
    out.AddLe(quint32{ 0 });
    out.AddLe(objectSize);
    out.AddLe(quint64{ MANAGER_ID });
    out.AddLe(this->containerMap);
    out.AddLe(quint64{ REAPER_ID });
    out.AddLe(quint32{ 0 });
    out.AddLe(static_cast<quint32>(std::min((this->places.total + BLOCKS_PER_VOLUME - 1) / BLOCKS_PER_VOLUME, MAX_VOLUMES)));
    out.AddLe(quint64{ VOLUME_ID });
    AddZeros(out, COUNTERS_POS - NApfsObject::HEADER_SIZE - out.GetBytes().size());
    out.AddLe(quint64{ 1 }); // how many checksums were written
    AddZeros(out, OBJECT_LIMITS_POS - NApfsObject::HEADER_SIZE - out.GetBytes().size());
    out.AddLe((this->places.total < SMALL_CONTAINER ? GetMainQueueLimit() : MIN_OBJECT_BLOCKS) << BLOCKS_SHIFT | OBJECTS_PER_VOLUME << OBJECTS_SHIFT | LIMIT_VERSION);
    return NApfsObject::Make(CONTAINER_ID, NApfsObject::EPHEMERAL | NApfsObject::CONTAINER, 0, out.GetBytes());
}

void NApfsLayout::MakeLayout()
{
    const auto fillTo = [this](quint64 block)
    {
        this->layout.AddZeros(block * BLOCK_SIZE - this->layout.GetSize());
    };
    const NBytes header = MakeContainerHeader();
    this->layout.AddData(header); // a copy
    this->layout.AddData(MakeCheckpointMap());
    this->layout.AddData(header);
    fillTo(this->places.data);
    this->layout.AddData(MakeManager());
    this->layout.AddData(MakeReaper());
    this->layout.AddData(MakeQueue(POOL_QUEUE_ID));
    this->layout.AddData(MakeQueue(MAIN_QUEUE_ID));
    fillTo(this->places.poolMaps);
    AddPool();
    fillTo(this->places.volume);
    for(const NPart& part : this->parts)
    {
        if(part.item)
        {
            this->layout.AddFile(*part.item);
            this->layout.Align(BLOCK_SIZE);
        }
        else
        {
            this->layout.AddData(part.block);
        }
    }
    fillTo(this->places.total);
}

}
