#include "NRefsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NReparsePoint.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ROOT_OBJECT = 0x600;
constexpr quint16 KIND_SELF = 0x10;
constexpr quint16 KIND_NAME = 0x30;
constexpr quint32 KIND_RECORD = 0x80000040;
constexpr quint16 KIND_DATA = 0x80;
constexpr quint16 KIND_REPARSE = 0xC0;
constexpr quint64 CURRENT_VERSION = 0x1000;

}

NRefsVolume::NRefsVolume(NFileReaderPtr file)
    : store(std::move(file))
{
    NItem root;
    root.object = ROOT_OBJECT;
    this->items.push_back(root);
}

bool NRefsVolume::IsMatch(const NFileReader& file)
{
    const bool isMatch = NRefsStore::IsMatch(file);
    return isMatch;
}

quint64 NRefsVolume::GetRoot() const
{
    return 0;
}

quint64 NRefsVolume::AddItem(NItem item)
{
    this->items.push_back(std::move(item));
    return this->items.size() - 1;
}

std::vector<NVolume::NName> NRefsVolume::ReadNames(quint64 id)
{
    constexpr quint64 KEY_HEADER_SIZE = 4;
    constexpr quint16 IS_LINK = 2; // the record is somewhere else
    constexpr quint64 OBJECT_PLACE = 8;
    constexpr quint64 MODIFIED_PLACE = 0x18;
    constexpr quint64 ATTRIBUTES_PLACE = 0x40;
    constexpr quint32 IS_DIRECTORY = 0x10000000;
    const quint64 directory = this->items.at(id).object;
    std::vector<NName> names;
    const NRefsStore::NHandler handler = [&](const NRefsStore::NRow& row)
    {
        NByteParser key(row.key);
        if(row.key.size() <= static_cast<qsizetype>(KEY_HEADER_SIZE) || key.ReadLe16() != KIND_NAME)
        {
            return;
        }
        const quint16 flags = key.ReadLe16();
        const QString name = NNameDecoder::DecodeUtf16(key.ReadBytes(key.GetLeft()));
        NItem item;
        if((flags & IS_LINK) == 0)
        {
            item.record = { row.page, row.position };
            names.push_back({ AddItem(std::move(item)), name });
            return;
        }
        NByteParser value(row.value);
        value.Seek(ATTRIBUTES_PLACE);
        if((value.ReadLe32() & IS_DIRECTORY) == 0)
        {
            const std::optional<quint64> file = FindMovedFile(row.value, directory);
            if(file)
            {
                names.push_back({ *file, name });
            }
            return;
        }
        item.tag = value.ReadLe32();
        value.Seek(OBJECT_PLACE);
        item.object = value.ReadLe64();
        value.Seek(MODIFIED_PLACE);
        item.modified = value.ReadLe64();
        names.push_back({ AddItem(std::move(item)), name });
    };
    this->store.ReadTable(directory, handler);
    return names;
}

// All names of a file lead to the same record. It stays in the directory where the file was made.
std::optional<quint64> NRefsVolume::FindMovedFile(const QByteArray& value, quint64 directory)
{
    NByteParser parser(value);
    const quint64 number = parser.ReadLe64();
    const quint64 home = parser.ReadLe64();
    const auto known = this->movedFiles.constFind({ home, number });
    if(known != this->movedFiles.cend())
    {
        return *known;
    }
    for(const quint64 place : { home, directory })
    {
        const QHash<quint64, NPlace>& records = GetRecords(place);
        const auto record = records.constFind(number);
        if(record != records.cend())
        {
            NItem item;
            item.record = *record;
            const quint64 id = AddItem(std::move(item));
            this->movedFiles.insert({ home, number }, id);
            return id;
        }
    }
    ThrowDamaged();
}

const QHash<quint64, NRefsVolume::NPlace>& NRefsVolume::GetRecords(quint64 directory)
{
    const auto known = this->recordsByDirectory.constFind(directory);
    if(known != this->recordsByDirectory.cend())
    {
        return *known;
    }
    QHash<quint64, NPlace> records;
    const NRefsStore::NHandler handler = [&records](const NRefsStore::NRow& row)
    {
        constexpr qsizetype KEY_SIZE = 24;
        NByteParser key(row.key);
        if(row.key.size() == KEY_SIZE && key.ReadLe32() == KIND_RECORD)
        {
            key.Skip(sizeof(quint32));
            const quint64 number = key.ReadLe64(); // the directory follows
            records.insert(number, { row.page, row.position });
        }
    };
    this->store.ReadTable(directory, handler);
    const auto added = this->recordsByDirectory.insert(directory, std::move(records));
    return *added;
}

std::optional<NVolume::NNode> NRefsVolume::ReadNode(quint64 id)
{
    constexpr quint64 MODIFIED_PLACE = 0x30;
    constexpr quint64 LINK_COUNT_PLACE = 0x98;
    const NItem& item = this->items.at(id);
    NNode node;
    quint64 modified = item.modified;
    NRecord record;
    if(item.object != 0)
    {
        node.entry.isDirectory = true;
        if(NReparsePoint::IsLink(item.tag))
        {
            const NRefsStore::NHandler handler = [this, &record](const NRefsStore::NRow& row)
            {
                if(NByteParser(row.key).ReadLe16() == KIND_SELF)
                {
                    record = ReadRecord(row.value);
                }
            };
            this->store.ReadTable(item.object, handler);
        }
    }
    else
    {
        const QByteArray value = this->store.ReadValue(item.record.page, item.record.position);
        record = ReadRecord(value);
        NByteParser parser(value);
        parser.Seek(MODIFIED_PLACE);
        modified = parser.ReadLe64();
        parser.Seek(LINK_COUNT_PLACE);
        node.hasLinks = parser.ReadLe32() > 1;
        node.hasData = true;
        node.entry.size = static_cast<qint64>(record.size);
    }
    node.entry.modified = NTimeDecoder::FromFileTime(modified);
    const quint32 tag = NReparsePoint::GetTag(record.reparse);
    if(NReparsePoint::IsDevice(tag))
    {
        return std::nullopt;
    }
    if(NReparsePoint::IsLink(tag))
    {
        node.entry.isDirectory = false;
        node.entry.linkTarget = NReparsePoint::ReadTarget(record.reparse);
        node.entry.size = 0;
        node.hasData = false;
    }
    return node;
}

NRefsVolume::NRecord NRefsVolume::ReadRecord(const QByteArray& value) const
{
    constexpr quint64 LENGTH_SIZE = 8; // comes first in the key
    constexpr quint32 MARK_SINGLE = 0x80000001;
    constexpr quint32 MARK_MULTIPLE = 0x80000002;
    constexpr quint64 HEADER_SIZE = 12;
    NRecord record;
    const NRefsStore::NHandler handler = [this, &record](const NRefsStore::NRow& row)
    {
        NByteParser key(row.key);
        key.Skip(LENGTH_SIZE);
        const quint32 mark = key.ReadLe32();
        const bool isMarked = mark == MARK_SINGLE || mark == MARK_MULTIPLE; // the first versions have none
        const quint16 kind = isMarked ? key.ReadLe16() : static_cast<quint16>(mark);
        if(kind == KIND_DATA)
        {
            ReadData(record, row, isMarked);
        }
        else if(kind == KIND_REPARSE)
        {
            NByteParser parser(row.value);
            parser.Skip(sizeof(quint32));
            const quint32 size = parser.ReadLe32();
            parser.Seek(HEADER_SIZE);
            record.reparse = parser.ReadBytes(size);
        }
    };
    this->store.ReadSmallTable(value, handler);
    if(record.size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
    {
        ThrowDamaged();
    }
    return record;
}

void NRefsVolume::ReadData(NRecord& record, const NRefsStore::NRow& row, bool isMarked) const
{
    constexpr quint32 TREE_PLACE = 0x88;
    constexpr quint64 VERSION_PLACE = 16;
    constexpr quint64 SIZE_PLACE = 0x38;
    constexpr quint64 OLD_SIZE_PLACE = 0x3C;
    constexpr quint64 FLAGS_PLACE = 0x50;
    constexpr quint64 OLD_FLAGS_PLACE = 0x28;
    constexpr quint64 SMALL_SIZE_PLACE = 0x20;
    constexpr quint64 SMALL_DATA_PLACE = 0x3C;
    constexpr quint32 IS_ENCRYPTED = 1U << 30;
    NByteParser parser(row.value);
    if(parser.ReadLe32() != TREE_PLACE)
    {
        constexpr quint32 SUMMARY_SIZE = 0x30;
        parser.Seek(12);
        if(parser.ReadLe32() == SUMMARY_SIZE)
        {
            parser.Seek(SMALL_SIZE_PLACE);
            record.size = parser.ReadLe64();
            parser.Seek(SMALL_DATA_PLACE);
            record.content = parser.ReadBytes(record.size);
        }
        return;
    }
    quint64 version = CURRENT_VERSION;
    if(isMarked)
    {
        NByteParser key(row.key);
        key.Seek(VERSION_PLACE);
        version = key.ReadLe64();
    }
    if(version < CURRENT_VERSION)
    {
        return; // only counts the versions
    }
    if(version == CURRENT_VERSION)
    {
        parser.Seek(isMarked ? SIZE_PLACE : OLD_SIZE_PLACE);
        record.size = parser.ReadLe64();
        record.validSize = std::min(parser.ReadLe64(), record.size);
        parser.Seek(isMarked ? FLAGS_PLACE : OLD_FLAGS_PLACE);
        record.isEncrypted = (parser.ReadLe32() & IS_ENCRYPTED) != 0;
    }
    std::vector<NExtent>& extents = record.versions[version];
    const NRefsStore::NHandler handler = [&extents](const NRefsStore::NRow& extentRow)
    {
        constexpr quint16 IS_WRITTEN = 0x10;
        constexpr quint16 IS_HOLE = 0x20;
        constexpr quint64 MAX_CLUSTERS = 1ULL << 52;
        constexpr size_t MAX_EXTENTS = 20'000'000;
        NByteParser extent(extentRow.value);
        NExtent item;
        item.cluster = extent.ReadLe64();
        const quint16 flags = extent.ReadLe16();
        extent.Skip(sizeof(quint16));
        item.first = extent.ReadLe64();
        item.count = extent.ReadLe32();
        if((flags & IS_WRITTEN) == 0 || (flags & IS_HOLE) != 0)
        {
            item.cluster.reset();
        }
        if(item.first > MAX_CLUSTERS || extents.size() >= MAX_EXTENTS)
        {
            ThrowDamaged();
        }
        extents.push_back(item);
    };
    this->store.ReadSmallTable(row.value, handler);
    std::ranges::sort(extents, {}, &NExtent::first);
}

NSourcePtr NRefsVolume::OpenData(quint64 id) const
{
    const NItem& item = this->items.at(id);
    const NRecord record = ReadRecord(this->store.ReadValue(item.record.page, item.record.position));
    NSourcePtr source;
    if(record.isEncrypted)
    {
        ThrowUnsupported(QStringLiteral("ReFS EFS"));
    }
    if(record.versions.empty())
    {
        source = std::make_unique<NMemorySource>(record.content);
    }
    else
    {
        source = std::make_unique<NRunSource>(this->store.GetFile(), MakeRuns(record));
    }
    return source;
}

std::vector<NDataRun> NRefsVolume::MakeRuns(const NRecord& record) const
{
    using NRange = std::pair<quint64, quint64>;
    const quint64 clusterSize = this->store.GetClusterSize();
    const quint64 end = record.size / clusterSize + (record.size % clusterSize != 0 ? 1 : 0);
    std::vector<NExtent> found;
    std::vector<NRange> missing{ { 0, end } };
    // What the current version does not have is the same as in the newest older one that has it.
    const auto addVersion = [&found, &missing](const std::vector<NExtent>& extents)
    {
        std::vector<NRange> left;
        for(const auto& [first, last] : missing)
        {
            quint64 position = first;
            auto extent = std::ranges::upper_bound(extents, position, {}, &NExtent::first);
            if(extent != extents.begin())
            {
                --extent;
            }
            for(; extent != extents.end() && extent->first < last; ++extent)
            {
                const quint64 start = std::max(extent->first, position);
                const quint64 stop = std::min(extent->first + extent->count, last);
                if(start >= stop)
                {
                    continue;
                }
                if(start > position)
                {
                    left.emplace_back(position, start);
                }
                NExtent part{ start, stop - start, extent->cluster };
                if(part.cluster)
                {
                    *part.cluster += start - extent->first;
                }
                found.push_back(part);
                position = stop;
            }
            if(position < last)
            {
                left.emplace_back(position, last);
            }
        }
        missing = std::move(left);
    };
    const auto current = record.versions.find(CURRENT_VERSION);
    if(current != record.versions.end())
    {
        addVersion(current->second);
    }
    for(const auto& [version, extents] : record.versions) // the newest first
    {
        if(version != CURRENT_VERSION)
        {
            addVersion(extents);
        }
    }
    for(const auto& [first, last] : missing)
    {
        found.push_back({ first, last - first, std::nullopt });
    }
    std::ranges::sort(found, {}, &NExtent::first);
    std::vector<NDataRun> runs;
    for(const NExtent& extent : found)
    {
        AddClusters(runs, extent);
    }
    NRunSource::Cut(runs, record.validSize);
    runs.push_back({ std::nullopt, record.size - record.validSize });
    return runs;
}

void NRefsVolume::AddClusters(std::vector<NDataRun>& runs, const NExtent& extent) const
{
    quint64 left = extent.count * this->store.GetClusterSize();
    if(!extent.cluster)
    {
        runs.push_back({ std::nullopt, left });
        return;
    }
    quint64 cluster = *extent.cluster;
    while(left > 0)
    {
        const NRefsStore::NPlace place = this->store.FindCluster(cluster);
        const quint64 size = std::min(left, place.size);
        runs.push_back({ place.offset, size });
        cluster = place.next;
        left -= size;
    }
}

}
