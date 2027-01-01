#include "NZfsPoolBuilder.h"

#include <QDateTime>
#include <QRandomGenerator>

#include "NZfsPairs.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 VERSION = 5000; // with features
constexpr quint64 TRANSACTION = NZfsStore::TRANSACTION;
constexpr quint64 LABEL_SIZE = 256ULL * 1024;
constexpr quint64 DISK_END = 2 * LABEL_SIZE;
constexpr quint64 RING_START = 128ULL * 1024;
constexpr size_t SMALL_BLOCK = 512;
constexpr size_t LARGE_BLOCK = 16384;

// The objects in the order in which they are written
[[maybe_unused]] constexpr quint64 DIRECTORY = 1;
constexpr quint64 ROOT_FOLDER = 2;
[[maybe_unused]] constexpr quint64 ROOT_PROPERTIES = 3;
[[maybe_unused]] constexpr quint64 ROOT_CHILDREN = 4;
constexpr quint64 MAIN_FOLDER = 5;
[[maybe_unused]] constexpr quint64 MAIN_PROPERTIES = 6;
[[maybe_unused]] constexpr quint64 MAIN_CHILDREN = 7;
constexpr quint64 FREE_FOLDER = 8;
[[maybe_unused]] constexpr quint64 FREE_PROPERTIES = 9;
[[maybe_unused]] constexpr quint64 FREE_CHILDREN = 10;
constexpr quint64 FREE_LIST = 11;
constexpr quint64 ORIGIN_FOLDER = 12;
[[maybe_unused]] constexpr quint64 ORIGIN_PROPERTIES = 13;
[[maybe_unused]] constexpr quint64 ORIGIN_CHILDREN = 14;
constexpr quint64 ORIGIN_DATASET = 15;
constexpr quint64 ORIGIN_SNAPSHOTS = 16;
constexpr quint64 SNAPSHOT_DEAD_LIST = 17;
constexpr quint64 ORIGIN_SNAPSHOT = 18;
constexpr quint64 ORIGIN_DEAD_LIST = 19;
constexpr quint64 ORIGIN_DEAD_BLOCKS = 20;
constexpr quint64 READ_FEATURES = 21;
constexpr quint64 WRITE_FEATURES = 22;
constexpr quint64 FEATURE_TEXTS = 23;
constexpr quint64 DATASET = 24;
constexpr quint64 DATASET_SNAPSHOTS = 25;
constexpr quint64 DATASET_DEAD_LIST = 26;
constexpr quint64 DATASET_DEAD_BLOCKS = 27;
constexpr quint64 NEXT_CLONES = 28;
constexpr quint64 CLONES = 29;
constexpr quint64 CONFIG = 30;
constexpr quint64 LATE_LIST = 31;
constexpr quint64 AREA_LIST = 32;
constexpr quint64 FIRST_AREA = 33;

struct NFeature
{
    QLatin1StringView name;
    QLatin1StringView text;
    bool isForZstd;
};

constexpr QLatin1StringView ZSTD_FEATURE("org.freebsd:zstd_compress");
constexpr std::array FEATURES{
    NFeature{ QLatin1StringView("org.illumos:lz4_compress"), QLatin1StringView("LZ4 compression algorithm support."), false },
    NFeature{ QLatin1StringView("com.delphix:extensible_dataset"), QLatin1StringView("Enhanced dataset functionality, used by other features."), true },
    NFeature{ ZSTD_FEATURE, QLatin1StringView("zstd compression algorithm support."), true },
};

[[nodiscard]] QByteArray ToBytes(QLatin1StringView text)
{
    return QByteArray(text.data(), text.size());
}

[[nodiscard]] QByteArray ToHex(quint64 number)
{
    constexpr int BASE = 16;
    const QByteArray text = QByteArray::number(number, BASE);
    return text;
}

}

NZfsPoolBuilder::NZfsPoolBuilder(NFileWriter& out, const NZfsStore& store, const NZfsStore::NPointer& dataset, NZfsStore::NMethod method, quint64 wantedSize)
    : out(out)
    , files(store)
    , dataset(dataset)
    , method(method)
    , wantedSize(wantedSize / LABEL_SIZE * LABEL_SIZE)
    , time(static_cast<quint64>(QDateTime::currentSecsSinceEpoch()))
    , poolNumber(QRandomGenerator::system()->generate64() | 1)
    , diskNumber(QRandomGenerator::system()->generate64() | 1)
{
    constexpr unsigned UNUSED_BITS = 8;
    for(quint64& number : this->numbers)
    {
        number = (QRandomGenerator::system()->generate64() >> UNUSED_BITS) | 1;
    }
}

void NZfsPoolBuilder::Write()
{
    NState state;
    NState last;
    do
    {
        last = state;
        state = WriteList(last);
    } while(state != last);

    const auto writeZeros = [this](quint64 end)
    {
        static const std::vector<quint8> ZEROS(1024 * 1024);
        while(this->out.GetPos() < end)
        {
            this->out.Write(ZEROS.data(), static_cast<size_t>(std::min<quint64>(end - this->out.GetPos(), ZEROS.size())));
        }
    };
    for(const auto& [address, data] : this->blocks)
    {
        writeZeros(DATA_START + address);
        this->out.Write(data);
    }
    writeZeros(state.diskSize);
    WriteLabels(state);
}

NZfsPoolBuilder::NState NZfsPoolBuilder::WriteList(const NState& state)
{
    constexpr quint64 IS_IN_BYTES = 1;
    constexpr size_t ID_START = 704;
    constexpr quint64 LIST_KIND = 1;
    constexpr qsizetype POINTERS_HEADER_SIZE = 48;
    this->blocks.clear();
    this->objects.assign(1, std::vector<quint8>(NZfsObject::SIZE)); // number 0 is never used
    this->store = std::make_unique<NZfsStore>(this->files.GetEnd(), false, [this](quint64 address, std::span<const quint8> data)
                                              {
                                                  this->blocks.emplace_back(address, std::vector<quint8>(data.begin(), data.end()));
                                              });

    NZfsTable directory;
    directory.Add("root_dataset", ROOT_FOLDER);
    directory.Add("config", CONFIG);
    directory.Add("sync_bplist", LATE_LIST);
    directory.Add("free_bpobj", FREE_LIST);
    directory.Add("features_for_read", READ_FEATURES);
    directory.Add("features_for_write", WRITE_FEATURES);
    directory.Add("feature_descriptions", FEATURE_TEXTS);
    directory.Add("deflate", IS_IN_BYTES);
    directory.Add("creation_version", VERSION);
    AddTable(NType::DIRECTORY, directory);

    NZfsTable properties;
    properties.Add("compression", static_cast<quint64>(this->method));
    NZfsTable children;
    children.Add("$MOS", MAIN_FOLDER);
    children.Add("$FREE", FREE_FOLDER);
    children.Add("$ORIGIN", ORIGIN_FOLDER);
    AddFolder({ DATASET, 0, ORIGIN_SNAPSHOT, 0, this->files.GetSums(), state.sums.used }, properties, children);
    AddFolder({ 0, ROOT_FOLDER, 0, 0, state.sums, 0 }, {}, {});
    AddFolder({ 0, ROOT_FOLDER, 0, 0, {}, 0 }, {}, {});
    AddEmptyList();
    AddFolder({ ORIGIN_DATASET, ROOT_FOLDER, 0, CLONES, {}, 0 }, {}, {});

    // The snapshot that all datasets come from
    const QByteArray deadHeader(NZfsObject::MAX_BONUS, '\0');
    AddDataset(DescribeOrigin(false), {});
    NZfsTable snapshots;
    snapshots.Add("$ORIGIN", ORIGIN_SNAPSHOT);
    AddTable(NType::SNAPSHOT_NAMES, snapshots);
    AddTable(NType::DEAD_LIST, {}, NType::DEAD_LIST_HEADER, deadHeader);
    AddDataset(DescribeOrigin(true), {});
    NZfsTable originDead;
    originDead.Add("0", ORIGIN_DEAD_BLOCKS);
    AddTable(NType::DEAD_LIST, originDead, NType::DEAD_LIST_HEADER, deadHeader);
    AddEmptyList();

    NZfsTable features;
    NZfsTable texts;
    for(const NFeature& feature : FEATURES)
    {
        if(!feature.isForZstd || this->method == NZfsStore::NMethod::ZSTD)
        {
            features.Add(ToBytes(feature.name), 1);
            texts.AddText(ToBytes(feature.name), ToBytes(feature.text));
        }
    }
    AddTable(NType::TABLE, features);
    AddTable(NType::TABLE, {});
    AddTable(NType::TABLE, texts);

    NZfsTable extra;
    if(this->method == NZfsStore::NMethod::ZSTD)
    {
        extra.Add(ToBytes(ZSTD_FEATURE), 0);
    }
    AddDataset(DescribeDataset(), extra);
    AddTable(NType::SNAPSHOT_NAMES, {});
    NZfsTable dead;
    dead.Add("0", DATASET_DEAD_BLOCKS);
    AddTable(NType::DEAD_LIST, dead, NType::DEAD_LIST_HEADER, deadHeader);
    AddEmptyList();
    NZfsTable clones;
    clones.Add(ToHex(DATASET), DATASET);
    AddTable(NType::NEXT_CLONES, clones);
    AddTable(NType::CLONES, clones);

    const QByteArray config = MakeConfig(state, false);
    std::vector<quint8> configBlock(config.begin(), config.end());
    configBlock.resize(LARGE_BLOCK);
    NByteBuilder configSize;
    configSize.AddLe(static_cast<quint64>(config.size()));
    AddObject({ NType::CONFIG, LARGE_BLOCK, NType::CONFIG_SIZE, QByteArray(configSize.GetBytes()) }, { configBlock });
    AddObject({ NType::POINTERS, LARGE_BLOCK, NType::POINTERS_HEADER, QByteArray(POINTERS_HEADER_SIZE, '\0') }, {});
    AddSpaceMaps(state);

    // The objects, and what leads to them
    constexpr size_t PER_BLOCK = LARGE_BLOCK / NZfsObject::SIZE;
    NZfsObject list(*this->store, NType::OBJECTS, NZfsObject::GetMaxPointers({}));
    const quint64 count = this->objects.size() - 1;
    for(size_t first = 0; first < this->objects.size(); first += PER_BLOCK)
    {
        NByteBuilder block;
        const size_t end = std::min(first + PER_BLOCK, this->objects.size());
        for(size_t index = first; index < end; index++)
        {
            block.AddBytes(this->objects[index]);
        }
        block.Pad(LARGE_BLOCK);
        list.AddBlock(block.GetBytes(), end - first - (first == 0 ? 1 : 0));
    }
    NByteBuilder set;
    set.AddBytes(NZfsObject::Describe({ NType::OBJECTS, LARGE_BLOCK }, list.Finish()));
    set.Pad(ID_START);
    set.AddLe(LIST_KIND);
    set.AddBytes(std::vector<quint8>(NZfsStore::SECTOR_SIZE - set.GetBytes().size()));
    this->root = this->store->Write(set.GetBytes(), { NType::OBJECT_SET, 0, count });

    // How large the disk has to be. ZFS keeps some space for itself, and there should be some for the user.
    constexpr quint64 MIN_SIZE = 64ULL * 1024 * 1024;
    constexpr quint64 MAX_RESERVE = 128ULL * 1024 * 1024;
    constexpr quint64 FREE_SPACE = 16ULL * 1024 * 1024;
    constexpr quint64 FREE_SHARE = 16;
    constexpr quint64 RESERVE_SHARE = 32;
    constexpr quint64 MAX_AREAS = 200;
    NState next;
    next.sums = this->store->GetSums();
    next.ranges = this->files.GetRanges();
    for(const NRange& range : this->store->GetRanges())
    {
        if(!next.ranges.empty() && next.ranges.back().end == range.start)
        {
            next.ranges.back().end = range.end;
        }
        else
        {
            next.ranges.push_back(range);
        }
    }
    const quint64 needed = this->store->GetEnd() + this->store->GetEnd() / FREE_SHARE + FREE_SPACE;
    const quint64 reserve = std::max(std::min(needed, MAX_RESERVE), needed / RESERVE_SHARE);
    const quint64 size = std::max(MIN_SIZE, DATA_START + needed + reserve + DISK_END);
    next.diskSize = std::max((size + LABEL_SIZE - 1) / LABEL_SIZE * LABEL_SIZE, this->wantedSize);
    next.areaShift = static_cast<unsigned>(std::countr_zero(NZfsStore::PART_SIZE));
    while((next.diskSize >> next.areaShift) > MAX_AREAS)
    {
        next.areaShift++;
    }
    return next;
}

void NZfsPoolBuilder::AddObject(const NZfsObject::NHead& head, const std::vector<std::vector<quint8>>& data)
{
    NZfsObject object(*this->store, head.type, NZfsObject::GetMaxPointers(head));
    for(const std::vector<quint8>& block : data)
    {
        object.AddBlock(block);
    }
    this->objects.push_back(NZfsObject::Describe(head, object.Finish()));
}

void NZfsPoolBuilder::AddTable(NType type, NZfsTable table, NType bonusType, const QByteArray& bonus)
{
    const NZfsTable::NResult result = table.Finish();
    AddObject({ type, result.blockSize, bonusType, bonus }, result.blocks);
}

// A list of blocks that will be free later
void NZfsPoolBuilder::AddEmptyList()
{
    constexpr qsizetype HEADER_SIZE = 48;
    AddObject({ NType::POINTERS, NZfsStore::MAX_BLOCK, NType::POINTERS_HEADER, QByteArray(HEADER_SIZE, '\0') }, {});
}

void NZfsPoolBuilder::AddFolder(const NFolder& folder, NZfsTable properties, NZfsTable children)
{
    constexpr size_t FIELDS_SIZE = 256;
    constexpr quint64 HAS_SHARES = 1;
    const quint64 self = this->objects.size();
    NByteBuilder fields;
    fields.AddLe(this->time);
    fields.AddLe(folder.dataset);
    fields.AddLe(folder.parent);
    fields.AddLe(folder.origin);
    fields.AddLe(self + 2);
    fields.AddLe(folder.sums.used + folder.inner);
    fields.AddLe(folder.sums.packed);
    fields.AddLe(folder.sums.plain);
    fields.AddLe(quint64{ 0 }); // limit
    fields.AddLe(quint64{ 0 }); // reserved space
    fields.AddLe(self + 1);
    fields.AddLe(quint64{ 0 }); // permissions
    fields.AddLe(HAS_SHARES);
    fields.AddLe(folder.sums.used); // by the dataset, by snapshots, by children, and reserved by both
    fields.AddLe(quint64{ 0 });
    fields.AddLe(folder.inner);
    fields.AddLe(quint64{ 0 });
    fields.AddLe(quint64{ 0 });
    fields.AddLe(folder.clones);
    fields.Pad(FIELDS_SIZE);
    AddObject({ NType::FOLDER, SMALL_BLOCK, NType::FOLDER, QByteArray(fields.GetBytes()) }, {});
    AddTable(NType::PROPERTIES, std::move(properties));
    AddTable(NType::FOLDER_NAMES, std::move(children));
}

// extra: what some features store for the dataset
void NZfsPoolBuilder::AddDataset(const QByteArray& fields, NZfsTable extra)
{
    const bool hasExtra = this->objects.size() == DATASET && this->method == NZfsStore::NMethod::ZSTD;
    if(hasExtra)
    {
        AddTable(NType::TABLE, std::move(extra), NType::DATASET, fields);
    }
    else
    {
        AddObject({ NType::DATASET, SMALL_BLOCK, NType::DATASET, fields }, {});
    }
}

QByteArray NZfsPoolBuilder::DescribeDataset() const
{
    constexpr quint64 IS_EXACT = 4;
    constexpr size_t POINTER_PLACE = 128;
    const NSums& sums = this->files.GetSums();
    NByteBuilder fields;
    fields.AddLe(ROOT_FOLDER);
    fields.AddLe(ORIGIN_SNAPSHOT);
    fields.AddLe(quint64{ 1 });
    fields.AddLe(quint64{ 0 });
    fields.AddLe(DATASET_SNAPSHOTS);
    fields.AddLe(quint64{ 0 });
    fields.AddLe(this->time);
    fields.AddLe(quint64{ 1 });
    fields.AddLe(DATASET_DEAD_LIST);
    fields.AddLe(sums.used);
    fields.AddLe(sums.packed);
    fields.AddLe(sums.plain);
    fields.AddLe(sums.used); // not shared with a snapshot
    fields.AddLe(this->numbers[0]);
    fields.AddLe(this->numbers[1]);
    fields.AddLe(IS_EXACT);
    fields.Pad(POINTER_PLACE);
    fields.AddBytes(this->dataset);
    fields.AddBytes(std::vector<quint8>(NZfsObject::MAX_BONUS - fields.GetBytes().size()));
    return QByteArray(fields.GetBytes());
}

QByteArray NZfsPoolBuilder::DescribeOrigin(bool isSnapshot) const
{
    constexpr quint64 IS_EXACT = 4;
    constexpr quint64 CHILD_COUNT = 2;
    constexpr size_t SUMS_SIZE = 4 * sizeof(quint64);
    constexpr size_t CLONES_PLACE = 256;
    NByteBuilder fields;
    fields.AddLe(ORIGIN_FOLDER);
    fields.AddLe(isSnapshot ? 0 : ORIGIN_SNAPSHOT);
    fields.AddLe(quint64{ isSnapshot ? 0U : 1U });
    fields.AddLe(isSnapshot ? ORIGIN_DATASET : 0);
    fields.AddLe(isSnapshot ? 0 : ORIGIN_SNAPSHOTS);
    fields.AddLe(isSnapshot ? CHILD_COUNT : 0);
    fields.AddLe(this->time);
    fields.AddLe(quint64{ 1 });
    fields.AddLe(isSnapshot ? SNAPSHOT_DEAD_LIST : ORIGIN_DEAD_LIST);
    fields.AddBytes(std::vector<quint8>(SUMS_SIZE));
    fields.AddLe(this->numbers[isSnapshot ? 2 : 4]);
    fields.AddLe(this->numbers[isSnapshot ? 3 : 5]);
    fields.AddLe(IS_EXACT);
    fields.AddBytes(std::vector<quint8>(CLONES_PLACE - fields.GetBytes().size()));
    fields.AddLe(isSnapshot ? NEXT_CLONES : 0);
    fields.AddBytes(std::vector<quint8>(NZfsObject::MAX_BONUS - fields.GetBytes().size()));
    return QByteArray(fields.GetBytes());
}

// Lists the parts of an area that are in use.
std::vector<quint8> NZfsPoolBuilder::DescribeArea(const NState& state, quint64 start, quint64& used)
{
    constexpr quint64 MAX_RUN = 32768;
    constexpr unsigned PLACE_SHIFT = 16;
    const quint64 end = start + (1ULL << state.areaShift);
    NByteBuilder out;
    used = 0;
    const auto first = std::ranges::upper_bound(state.ranges, start, {}, &NRange::end);
    for(auto range = first; range != state.ranges.end() && range->start < end; ++range)
    {
        const quint64 rangeEnd = (std::min(range->end, end) - start) >> NZfsStore::SECTOR_SHIFT;
        for(quint64 sector = (std::max(range->start, start) - start) >> NZfsStore::SECTOR_SHIFT; sector < rangeEnd;)
        {
            const quint64 count = std::min(rangeEnd - sector, MAX_RUN);
            out.AddLe((sector << PLACE_SHIFT) | (count - 1));
            sector += count;
            used += count << NZfsStore::SECTOR_SHIFT;
        }
    }
    return out.GetBytes();
}

void NZfsPoolBuilder::AddSpaceMaps(const NState& state)
{
    const quint64 dataSize = state.diskSize > 0 ? state.diskSize - DATA_START - DISK_END : 0;
    const quint64 areaCount = state.diskSize > 0 ? dataSize >> state.areaShift : 0;
    std::vector<std::pair<std::vector<quint8>, quint64>> maps;
    NByteBuilder numbers;
    for(quint64 area = 0; area < areaCount; area++)
    {
        quint64 used = 0;
        const std::vector<quint8> map = DescribeArea(state, area << state.areaShift, used);
        numbers.AddLe(used > 0 ? FIRST_AREA + maps.size() : 0);
        if(used > 0)
        {
            maps.emplace_back(map, used);
        }
    }
    numbers.AddLe(quint64{ 0 }); // so that the block is never empty
    numbers.Pad(SMALL_BLOCK);
    AddObject({ NType::NUMBERS, numbers.GetBytes().size() }, { numbers.GetBytes() });
    for(const auto& [map, used] : maps)
    {
        NByteBuilder header;
        header.AddLe(quint64{ this->objects.size() });
        header.AddLe(quint64{ map.size() });
        header.AddLe(used);
        std::vector<std::vector<quint8>> parts;
        for(size_t start = 0; start < map.size(); start += NZfsStore::SECTOR_SIZE)
        {
            const std::span<const quint8> part = std::span(map).subspan(start, std::min<size_t>(NZfsStore::SECTOR_SIZE, map.size() - start));
            parts.emplace_back(part.begin(), part.end());
            parts.back().resize(NZfsStore::SECTOR_SIZE);
        }
        AddObject({ NType::SPACE, NZfsStore::SECTOR_SIZE, NType::SPACE_HEADER, QByteArray(header.GetBytes()) }, parts);
    }
}

QByteArray NZfsPoolBuilder::MakeConfig(const NState& state, bool isLabel) const
{
    constexpr quint64 IS_EXPORTED = 1;
    NZfsPairs disk;
    disk.AddText("type", "file");
    disk.Add("id", 0);
    disk.Add("guid", this->diskNumber);
    disk.Add("metaslab_array", AREA_LIST);
    disk.Add("metaslab_shift", state.areaShift);
    disk.Add("ashift", NZfsStore::SECTOR_SHIFT);
    disk.Add("asize", state.diskSize - DATA_START - DISK_END);
    disk.Add("is_log", 0);
    disk.Add("create_txg", TRANSACTION);

    NZfsPairs config;
    config.Add("version", VERSION);
    config.AddText("name", "archive");
    config.Add("state", IS_EXPORTED);
    config.Add("txg", TRANSACTION);
    config.Add("pool_guid", this->poolNumber);
    if(isLabel)
    {
        config.Add("top_guid", this->diskNumber);
        config.Add("guid", this->diskNumber);
        config.Add("vdev_children", 1);
        config.AddList("vdev_tree", disk);
    }
    else
    {
        NZfsPairs all;
        all.AddText("type", "root");
        all.Add("id", 0);
        all.Add("guid", this->poolNumber);
        all.Add("create_txg", TRANSACTION);
        all.AddArray("children", disk);
        config.Add("vdev_children", 1);
        config.AddList("vdev_tree", all);
    }
    config.AddList("features_for_read", {});
    const QByteArray bytes = config.Finish();
    return bytes;
}

void NZfsPoolBuilder::WriteLabels(const NState& state)
{
    constexpr quint64 MAGIC = 0x00BAB10C;
    constexpr quint64 SAFETY_MAGIC = 0xA11CEA11;
    constexpr quint64 START_AREA = 8ULL * 1024; // for the start of the system
    constexpr quint64 CONFIG_AREA = 16ULL * 1024;
    constexpr size_t ROOT_SIZE = NZfsStore::SECTOR_SIZE;
    const QByteArray config = MakeConfig(state, true);
    NByteBuilder root;
    root.AddLe(MAGIC);
    root.AddLe(VERSION);
    root.AddLe(TRANSACTION);
    root.AddLe(this->poolNumber + this->diskNumber);
    root.AddLe(this->time);
    root.AddBytes(this->root);
    root.AddLe(VERSION);
    root.AddLe(SAFETY_MAGIC);
    root.Pad(ROOT_SIZE);
    for(const quint64 label : { quint64{ 0 }, LABEL_SIZE, state.diskSize - 2 * LABEL_SIZE, state.diskSize - LABEL_SIZE })
    {
        std::vector<quint8> start(CONFIG_AREA - START_AREA);
        NZfsStore::AddSum(start, label + START_AREA);
        this->out.WriteAt(label + START_AREA, start);

        std::vector<quint8> configBlock(config.begin(), config.end());
        configBlock.resize(RING_START - CONFIG_AREA);
        NZfsStore::AddSum(configBlock, label + CONFIG_AREA);
        this->out.WriteAt(label + CONFIG_AREA, configBlock);

        const quint64 place = label + RING_START + TRANSACTION * ROOT_SIZE;
        std::vector<quint8> rootBlock = root.GetBytes();
        NZfsStore::AddSum(rootBlock, place);
        this->out.WriteAt(place, rootBlock);
    }
}

}
