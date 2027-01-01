#include "NNtfsLayout.h"

#include "NPackField.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 CLUSTER_SIZE = NNtfsRecord::CLUSTER_SIZE;
constexpr quint64 SECTOR_SIZE = 512;
constexpr quint32 HIDDEN = 0x02;
constexpr quint32 SYSTEM = 0x04;
constexpr quint32 NORMAL = 0x20;
constexpr quint32 IS_LINK = 0x400;
constexpr quint32 FOLDER = 0x10000000; // only next to names
constexpr quint32 HAS_OTHER_INDEX = 0x20000000;
constexpr quint32 LINK_KIND = 0xA000000C;
constexpr quint32 RULE_NAMES = 1;
constexpr quint32 RULE_NUMBER = 0x10;
constexpr quint32 RULE_OWNER = 0x11;
constexpr quint32 RULE_SECURITY = 0x12;
constexpr quint32 RULE_NUMBERS = 0x13;
constexpr quint32 SECURITY_ID = 0x100; // the only one on the volume
constexpr size_t MAX_ROOT_SIZE = 200;  // of a list of names, which leaves room for the longest name of the folder
const QString NAMES_INDEX = QStringLiteral("$I30");

// Everybody may do everything.
[[nodiscard]] std::vector<quint8> MakeRights()
{
    const QByteArray rights = QByteArray::fromHex("010004803000000040000000000000001400000002001c000100000000031400ff011f00010100000000000100000000"
                                                  "01020000000000052000000020020000"
                                                  "01020000000000052000000020020000");
    return { rights.begin(), rights.end() };
}

[[nodiscard]] quint32 GetSecurityHash(std::span<const quint8> rights)
{
    constexpr int TURN = 3;
    quint32 hash = 0;
    for(size_t index = 0; index + sizeof(quint32) <= rights.size(); index += sizeof(quint32))
    {
        hash = std::rotl(hash, TURN) + qFromLittleEndian<quint32>(rights.data() + index);
    }
    return hash;
}

// What the indexes of the security file say about the only entry
[[nodiscard]] std::vector<quint8> MakeSecurityHeader()
{
    constexpr size_t HEADER_SIZE = 20;
    const std::vector<quint8> rights = MakeRights();
    NByteBuilder out;
    out.AddLe(GetSecurityHash(rights));
    out.AddLe(SECURITY_ID);
    out.AddLe(quint64{ 0 });
    out.AddLe(static_cast<quint32>(HEADER_SIZE + rights.size()));
    return out.GetBytes();
}

void AddText(NByteBuilder& out, const QString& text)
{
    for(const QChar letter : text)
    {
        out.AddLe(quint16{ letter.unicode() });
    }
}

void SetBits(std::vector<quint8>& bytes, quint64 first, quint64 count)
{
    for(quint64 bit = first; bit < first + count; bit++)
    {
        bytes[static_cast<size_t>(bit / 8)] |= static_cast<quint8>(1 << bit % 8);
    }
}

// Bitmaps have whole numbers of 8 bytes.
[[nodiscard]] size_t GetBitmapSize(quint64 bitCount)
{
    constexpr size_t BITS = 64;
    return static_cast<size_t>((bitCount + BITS - 1) / BITS) * sizeof(quint64);
}

}

NNtfsLayout::NNtfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size)
    : tree(items)
    , volumeName(volumeName.left(128))
    , wantedSize(size)
    , now(NTimeEncoder::ToFileTime(QDateTime::currentDateTimeUtc()))
    , letters(MakeLetters())
{
    AddSystemFiles();
    AddFiles();
    MakeIndexes();
    PlaceFiles();
    MakeIndex(ROOT); // again, because now the sizes of the special files are known
    MakeLayout();
}

const NPackLayout& NNtfsLayout::GetLayout() const
{
    return this->layout;
}

void NNtfsLayout::AddSystemFiles()
{
    constexpr std::array NAMES{ "$MFT", "$MFTMirr", "$LogFile", "$Volume", "$AttrDef", ".", "$Bitmap", "$Boot", "$BadClus", "$Secure", "$UpCase", "$Extend" };
    constexpr std::array EXTENSION_NAMES{ "$Quota", "$ObjId", "$Reparse" };
    this->files.resize(FIRST_FILE);
    for(quint32 number = 0; number < FIRST_FILE; number++)
    {
        NFile& file = this->files[number];
        file.flags = HIDDEN | SYSTEM;
        file.time = this->now;
        file.parent = ROOT;
        if(number < NAMES.size())
        {
            file.name = QLatin1StringView(NAMES[number]);
        }
        else if(number >= QUOTA)
        {
            file.name = QLatin1StringView(EXTENSION_NAMES[number - QUOTA]);
            file.parent = EXTENSIONS;
            file.flags |= NORMAL | HAS_OTHER_INDEX;
        }
    }
    this->files[SECURITY].flags |= HAS_OTHER_INDEX;
    this->files[ROOT].isFolder = true;
    this->files[EXTENSIONS].isFolder = true;
    this->files[ROOT].node = &this->tree.GetRoot();
}

void NNtfsLayout::AddFiles()
{
    constexpr qsizetype MAX_NAME_SIZE = 255;
    const auto getNumber = [](const NPackNode* node)
    {
        return node->parent ? static_cast<quint32>(FIRST_FILE + node->index - 1) : quint32{ ROOT };
    };
    for(const auto& node : this->tree.GetNodes())
    {
        if(!node->parent)
        {
            continue;
        }
        if(node->name.size() > MAX_NAME_SIZE)
        {
            ThrowUnsupported(node->item->path);
        }
        NFile file;
        file.node = node.get();
        file.name = node->name;
        file.parent = getNumber(node->parent);
        file.isFolder = node->IsDirectory();
        file.flags = file.isFolder ? 0 : NORMAL;
        file.time = node->item->modified.isValid() ? NTimeEncoder::ToFileTime(node->item->modified) : this->now;
        if(node->item->IsLink())
        {
            file.link = MakeLink(node->item->linkTarget);
            file.flags |= IS_LINK;
        }
        else
        {
            file.size = file.isFolder ? 0 : node->item->size;
        }
        this->files.push_back(std::move(file));
    }
}

QString NNtfsLayout::ToUpper(const QString& name) const
{
    QString upper = name;
    for(QChar& letter : upper)
    {
        letter = QChar(qFromLittleEndian<quint16>(this->letters.data() + letter.unicode() * sizeof(quint16)));
    }
    return upper;
}

void NNtfsLayout::MakeIndex(quint32 folder)
{
    struct NKey
    {
        QString upper;
        quint32 number;
    };
    std::vector<NKey> keys;
    for(const quint32 child : this->files[folder].children)
    {
        keys.push_back({ ToUpper(this->files[child].name), child });
    }
    std::ranges::sort(keys, [this](const NKey& first, const NKey& second)
                      {
                          return std::tie(first.upper, this->files[first.number].name) < std::tie(second.upper, this->files[second.number].name);
                      });
    std::vector<NNtfsIndex::NEntry> entries;
    for(const NKey& key : keys)
    {
        entries.push_back({ GetReference(key.number), MakeName(key.number), {} });
    }
    this->files[folder].index.emplace(entries, NNtfsIndex::NSorting{ static_cast<quint32>(NKind::NAME), RULE_NAMES }, MAX_ROOT_SIZE);
}

void NNtfsLayout::MakeIndexes()
{
    for(quint32 number = 0; number < this->files.size(); number++)
    {
        const NFile& file = this->files[number];
        if(!file.name.isEmpty())
        {
            this->files[file.parent].children.push_back(number);
        }
    }
    for(quint32 number = 0; number < this->files.size(); number++)
    {
        if(this->files[number].isFolder)
        {
            MakeIndex(number);
        }
    }

    constexpr quint64 DATA_START = 28; // of the entries, which have no data
    std::vector<NNtfsIndex::NEntry> links;
    for(quint32 number = FIRST_FILE; number < this->files.size(); number++)
    {
        if(!this->files[number].link.empty())
        {
            NByteBuilder key;
            key.AddLe(LINK_KIND);
            key.AddLe(GetReference(number));
            links.push_back({ DATA_START, key.GetBytes(), {} });
        }
    }
    this->files[LINKS].index.emplace(links, NNtfsIndex::NSorting{ 0, RULE_NUMBERS }, MAX_ROOT_SIZE);
}

NNtfsLayout::NPlace NNtfsLayout::Allocate(quint64 size)
{
    NPlace place;
    if(size > 0)
    {
        place = { size, this->nextCluster, (size + CLUSTER_SIZE - 1) / CLUSTER_SIZE };
        this->nextCluster += place.count;
    }
    return place;
}

void NNtfsLayout::PlaceFiles()
{
    constexpr quint64 BOOT_SIZE = 8192;
    constexpr quint64 COPY_SIZE = 4 * NNtfsRecord::SIZE;
    constexpr quint64 MIN_LOG_SIZE = 2 * 1024 * 1024;
    constexpr quint64 MAX_LOG_SIZE = 32 * 1024 * 1024;
    constexpr quint64 LOG_SHARE = 256;
    constexpr quint64 FREE_SHARE = 32; // one of so many clusters stays free
    constexpr quint64 MIN_FREE_CLUSTERS = 128;
    constexpr quint64 RECORDS_PER_CLUSTER = CLUSTER_SIZE / NNtfsRecord::SIZE;
    constexpr quint64 MAX_RECORD_BITMAP = 64; // in the record of a folder, in bytes
    constexpr quint64 BITS_PER_CLUSTER = CLUSTER_SIZE * 8;
    constexpr quint64 RECORD_ROOM = 64; // for files that are added later
    this->recordCount = (this->files.size() + RECORD_ROOM + RECORDS_PER_CLUSTER - 1) / RECORDS_PER_CLUSTER * RECORDS_PER_CLUSTER;

    quint64 total = 0;
    for(const NFile& file : this->files)
    {
        total += file.size;
    }
    this->files[BOOT].data = Allocate(BOOT_SIZE);
    this->files[TABLE_COPY].data = Allocate(COPY_SIZE);
    this->files[LOG].data = Allocate(std::clamp(total / LOG_SHARE / CLUSTER_SIZE * CLUSTER_SIZE, MIN_LOG_SIZE, MAX_LOG_SIZE));
    this->files[KINDS].data = Allocate(MakeKinds().size());
    this->files[LETTERS].data = Allocate(this->letters.size());
    this->files[SECURITY].data = Allocate(MakeSecurity().size());
    this->tableBitmap = Allocate(GetBitmapSize(this->recordCount));
    this->files[TABLE].data = Allocate(this->recordCount * NNtfsRecord::SIZE);
    for(NFile& file : this->files)
    {
        if(file.index)
        {
            const quint64 blockSize = file.index->GetBlocks().size();
            const size_t bitmapSize = GetBitmapSize(blockSize / NNtfsIndex::BLOCK_SIZE);
            file.indexPlace = Allocate(blockSize);
            file.bitmapPlace = Allocate(bitmapSize > MAX_RECORD_BITMAP ? bitmapSize : 0);
        }
    }
    for(NFile& file : this->files)
    {
        if(file.size > 0)
        {
            file.data = Allocate(file.size);
        }
    }

    // The bitmap of the clusters is behind everything, because its size depends on the rest.
    const quint64 needed = this->nextCluster + this->nextCluster / FREE_SHARE + MIN_FREE_CLUSTERS;
    this->clusterCount = std::max(needed + needed / BITS_PER_CLUSTER + 2, this->wantedSize > SECTOR_SIZE ? (this->wantedSize - SECTOR_SIZE) / CLUSTER_SIZE : 0);
    if(this->clusterCount > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->files[BITMAP].data = Allocate(GetBitmapSize(this->clusterCount));
}

quint16 NNtfsLayout::GetSequence(quint32 number)
{
    return number > 0 && number < FIRST_UNUSED ? static_cast<quint16>(number) : quint16{ 1 };
}

quint64 NNtfsLayout::GetReference(quint32 number)
{
    constexpr int NUMBER_BITS = 48;
    return number | quint64{ GetSequence(number) } << NUMBER_BITS;
}

NNtfsLayout::NBytes NNtfsLayout::MakeLink(const QString& target)
{
    constexpr quint32 IS_RELATIVE = 1;
    constexpr size_t HEADER_SIZE = 12;
    constexpr quint64 MAX_SIZE = 200; // fits in the record next to the longest name
    const QString path = QString(target).replace(QLatin1Char('/'), QLatin1Char('\\'));
    const quint16 size = static_cast<quint16>(path.size() * static_cast<qsizetype>(sizeof(quint16)));
    if(static_cast<quint64>(path.size()) * sizeof(quint16) > MAX_SIZE)
    {
        ThrowUnsupported(target);
    }
    NByteBuilder out;
    out.AddLe(LINK_KIND);
    out.AddLe(static_cast<quint16>(HEADER_SIZE + size));
    out.AddLe(quint16{ 0 });
    for(int count = 0; count < 2; count++) // for the system, and for people
    {
        out.AddLe(quint16{ 0 });
        out.AddLe(size);
    }
    out.AddLe(IS_RELATIVE);
    AddText(out, path);
    return out.GetBytes();
}

NNtfsLayout::NBytes NNtfsLayout::MakeName(quint32 number) const
{
    constexpr quint8 ANY_LETTERS = 0;
    constexpr quint8 WINDOWS = 1;
    constexpr quint8 WINDOWS_AND_DOS = 3;
    constexpr int TIME_COUNT = 4;
    const NFile& file = this->files[number];
    const quint64 size = std::max(file.size, file.data.size);
    const bool isStrange = std::ranges::any_of(file.name, [](QChar letter)
                                               {
                                                   return letter.unicode() < 0x20 || QLatin1StringView("\"*/:<>?\\|").contains(letter);
                                               });
    NByteBuilder out;
    out.AddLe(GetReference(file.parent));
    for(int count = 0; count < TIME_COUNT; count++)
    {
        out.AddLe(file.time);
    }
    out.AddLe((size + CLUSTER_SIZE - 1) / CLUSTER_SIZE * CLUSTER_SIZE);
    out.AddLe(size);
    out.AddLe(file.flags | (file.isFolder ? FOLDER : 0));
    out.AddLe(file.link.empty() ? quint32{ 0 } : LINK_KIND);
    out.AddU8(static_cast<quint8>(file.name.size()));
    out.AddU8(number < FIRST_FILE ? WINDOWS_AND_DOS : isStrange ? ANY_LETTERS
                                                                : WINDOWS);
    AddText(out, file.name);
    return out.GetBytes();
}

NNtfsLayout::NBytes NNtfsLayout::MakeStandard(const NFile& file) const
{
    constexpr int TIME_COUNT = 4;
    constexpr size_t SIZE = 72;
    NByteBuilder out;
    for(int count = 0; count < TIME_COUNT; count++)
    {
        out.AddLe(file.time);
    }
    out.AddLe(file.flags & ~HAS_OTHER_INDEX);
    out.AddBytes(QByteArray(16, '\0')); // versions and the owner for quotas
    out.AddLe(SECURITY_ID);
    out.Pad(SIZE);
    return out.GetBytes();
}

void NNtfsLayout::AddIndex(NNtfsRecord& record, const NFile& file, const QString& name)
{
    record.AddValue(NKind::INDEX_ROOT, name, file.index->GetRoot());
    if(file.indexPlace.size == 0)
    {
        return;
    }
    record.AddStream(NKind::INDEX_BLOCKS, name, file.indexPlace);
    if(file.bitmapPlace.size > 0)
    {
        record.AddStream(NKind::BITMAP, name, file.bitmapPlace);
    }
    else
    {
        NBytes bitmap(GetBitmapSize(file.indexPlace.count));
        SetBits(bitmap, 0, file.indexPlace.count);
        record.AddValue(NKind::BITMAP, name, bitmap);
    }
}

// What only one of the files of the volume has
void NNtfsLayout::AddSpecialParts(NNtfsRecord& record, quint32 number) const
{
    constexpr size_t MAX_SPECIAL_SIZE = 512;
    const NFile& file = this->files[number];
    const auto addIndex = [&record](const QString& name, quint32 rule, const std::vector<NNtfsIndex::NEntry>& entries)
    {
        record.AddValue(NKind::INDEX_ROOT, name, NNtfsIndex(entries, { 0, rule }, MAX_SPECIAL_SIZE).GetRoot());
    };
    switch(number)
    {
    case TABLE:
        record.AddStream(NKind::DATA, {}, file.data);
        record.AddStream(NKind::BITMAP, {}, this->tableBitmap);
        break;
    case VOLUME:
    {
        constexpr quint16 VERSION = 0x0103; // 3.1
        NByteBuilder name;
        AddText(name, this->volumeName);
        NByteBuilder info;
        info.AddLe(quint64{ 0 });
        info.AddLe(VERSION);
        info.AddLe(quint16{ 0 });
        record.AddValue(NKind::VOLUME_NAME, {}, name.GetBytes());
        record.AddValue(NKind::VOLUME_INFO, {}, info.GetBytes());
        record.AddValue(NKind::DATA, {}, {});
        break;
    }
    case BROKEN:
        record.AddValue(NKind::DATA, {}, {});
        record.AddHole(QStringLiteral("$Bad"), this->clusterCount);
        break;
    case SECURITY:
    {
        const NBytes header = MakeSecurityHeader();
        NByteBuilder hashData;
        hashData.AddBytes(header);
        hashData.AddLe(quint32{ 0x00490049 });                                             // "II"
        const std::span<const quint8> keys = std::span(header).first(2 * sizeof(quint32)); // the hash and the number
        const std::span<const quint8> idKey = keys.subspan(sizeof(quint32));
        record.AddStream(NKind::DATA, QStringLiteral("$SDS"), file.data);
        addIndex(QStringLiteral("$SDH"), RULE_SECURITY, { { 0, { keys.begin(), keys.end() }, hashData.GetBytes() } });
        addIndex(QStringLiteral("$SII"), RULE_NUMBER, { { 0, { idKey.begin(), idKey.end() }, header } });
        break;
    }
    case QUOTA:
    {
        constexpr quint32 VERSION_2 = 2;
        constexpr quint32 DEFAULT_LIMITS = 1;
        NByteBuilder key;
        key.AddLe(quint32{ 1 }); // the settings for new owners
        NByteBuilder data;
        data.AddLe(VERSION_2);
        data.AddLe(DEFAULT_LIMITS);
        data.AddLe(quint64{ 0 });
        data.AddLe(this->now);
        data.AddLe(std::numeric_limits<quint64>::max());
        data.AddLe(std::numeric_limits<quint64>::max());
        data.AddLe(quint64{ 0 });
        addIndex(QStringLiteral("$O"), RULE_OWNER, {});
        addIndex(QStringLiteral("$Q"), RULE_NUMBER, { { 0, key.GetBytes(), data.GetBytes() } });
        break;
    }
    case OBJECT_IDS:
        addIndex(QStringLiteral("$O"), RULE_NUMBERS, {});
        break;
    default:
        if(file.data.size > 0)
        {
            record.AddStream(NKind::DATA, {}, file.data);
        }
        else if(number >= FIRST_RESERVED && number < FIRST_UNUSED)
        {
            record.AddValue(NKind::DATA, {}, {});
        }
        break;
    }
}

NNtfsLayout::NBytes NNtfsLayout::MakeRecord(quint32 number) const
{
    NNtfsRecord record;
    int flags = NNtfsRecord::UNUSED;
    const bool isUsed = number < FIRST_UNUSED || (number >= QUOTA && number < this->files.size());
    if(isUsed)
    {
        const NFile& file = this->files[number];
        flags = NNtfsRecord::USED | (file.isFolder ? NNtfsRecord::IS_FOLDER : 0) | (file.flags & HAS_OTHER_INDEX ? NNtfsRecord::HAS_OTHER_INDEX : 0);
        flags |= file.parent == EXTENSIONS ? NNtfsRecord::IS_EXTENSION : 0;
        record.AddValue(NKind::STANDARD, {}, MakeStandard(file));
        if(!file.name.isEmpty())
        {
            record.AddValue(NKind::NAME, {}, MakeName(number));
        }
        if(file.index)
        {
            AddIndex(record, file, file.isFolder ? NAMES_INDEX : QStringLiteral("$R"));
        }
        else if(number < FIRST_FILE)
        {
            AddSpecialParts(record, number);
        }
        else if(file.data.size > 0)
        {
            record.AddStream(NKind::DATA, {}, file.data);
        }
        else
        {
            record.AddValue(NKind::DATA, {}, {});
        }
        if(!file.link.empty())
        {
            record.AddValue(NKind::LINK, {}, file.link);
        }
    }
    const NBytes bytes = record.Finish(number, GetSequence(number), flags);
    return bytes;
}

NNtfsLayout::NBytes NNtfsLayout::MakeTable() const
{
    NBytes table;
    table.reserve(static_cast<size_t>(this->recordCount * NNtfsRecord::SIZE));
    for(quint32 number = 0; number < this->recordCount; number++)
    {
        const NBytes record = MakeRecord(number);
        table.insert(table.end(), record.begin(), record.end());
    }
    return table;
}

NNtfsLayout::NBytes NNtfsLayout::MakeTableBitmap() const
{
    NBytes bitmap(GetBitmapSize(this->recordCount));
    SetBits(bitmap, 0, FIRST_UNUSED);
    SetBits(bitmap, QUOTA, this->files.size() - QUOTA);
    SetBits(bitmap, this->recordCount, bitmap.size() * 8 - this->recordCount);
    return bitmap;
}

NNtfsLayout::NBytes NNtfsLayout::MakeBitmap() const
{
    NBytes bitmap(GetBitmapSize(this->clusterCount));
    SetBits(bitmap, 0, this->nextCluster);
    SetBits(bitmap, this->clusterCount, bitmap.size() * 8 - this->clusterCount); // behind the end
    return bitmap;
}

NNtfsLayout::NBytes NNtfsLayout::MakeBoot() const
{
    constexpr quint8 RECORD_SHIFT = 0xF6; // -10 stands for 1024 bytes
    constexpr quint16 SECTORS_PER_TRACK = 63;
    constexpr quint16 HEADS = 255;
    constexpr quint8 HARD_DISK = 0xF8;
    constexpr size_t COUNT_FIELD = 0x28;
    constexpr size_t END_FIELD = 510;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("\xEB\x52\x90NTFS    "));
    out.AddLe(static_cast<quint16>(SECTOR_SIZE));
    out.AddU8(static_cast<quint8>(CLUSTER_SIZE / SECTOR_SIZE));
    out.AddBytes(QByteArray(7, '\0'));
    out.AddU8(HARD_DISK);
    out.AddLe(quint16{ 0 });
    out.AddLe(SECTORS_PER_TRACK);
    out.AddLe(HEADS);
    out.Pad(4);
    out.AddBytes(QByteArray(static_cast<qsizetype>(COUNT_FIELD - sizeof(quint32) - out.GetBytes().size()), '\0'));
    out.AddLe(quint32{ 0x00800080 });
    out.AddLe(std::max(this->clusterCount * CLUSTER_SIZE, this->wantedSize > SECTOR_SIZE ? this->wantedSize - SECTOR_SIZE : 0) / SECTOR_SIZE);
    out.AddLe(this->files[TABLE].data.start);
    out.AddLe(this->files[TABLE_COPY].data.start);
    out.AddLe(quint32{ RECORD_SHIFT });
    out.AddLe(quint32{ 1 }); // clusters in a block of an index
    out.AddLe(this->now);    // a number that other volumes do not have
    out.AddLe(quint32{ 0 });
    out.AddBytes(QByteArray(static_cast<qsizetype>(END_FIELD - out.GetBytes().size()), '\0'));
    out.AddLe(quint16{ 0xAA55 });
    return out.GetBytes();
}

// The entry is there twice, and both are far enough from each other.
NNtfsLayout::NBytes NNtfsLayout::MakeSecurity() const
{
    constexpr size_t COPY_START = 256 * 1024;
    NBytes entry = MakeSecurityHeader();
    const NBytes rights = MakeRights();
    entry.insert(entry.end(), rights.begin(), rights.end());
    NBytes stream = entry;
    stream.resize(COPY_START);
    stream.insert(stream.end(), entry.begin(), entry.end());
    return stream;
}

// The kinds of attributes that files can have
NNtfsLayout::NBytes NNtfsLayout::MakeKinds()
{
    constexpr quint64 ANY = std::numeric_limits<quint64>::max();
    constexpr quint32 IN_INDEX = 0x02;
    constexpr quint32 IN_RECORD = 0x40;
    constexpr quint32 ANYWHERE = 0x80;
    constexpr size_t NAME_SIZE = 128;
    constexpr size_t TABLE_SIZE = 2560;
    struct NAttribute
    {
        const char* name;
        quint32 kind;
        quint32 flags;
        quint64 minSize;
        quint64 maxSize;
    };
    constexpr std::array ATTRIBUTES{
        NAttribute{ "$STANDARD_INFORMATION", 0x10, IN_RECORD, 48, 72 },
        NAttribute{ "$ATTRIBUTE_LIST", 0x20, ANYWHERE, 0, ANY },
        NAttribute{ "$FILE_NAME", 0x30, IN_RECORD | IN_INDEX, 68, 578 },
        NAttribute{ "$OBJECT_ID", 0x40, IN_RECORD, 0, 256 },
        NAttribute{ "$SECURITY_DESCRIPTOR", 0x50, ANYWHERE, 0, ANY },
        NAttribute{ "$VOLUME_NAME", 0x60, IN_RECORD, 2, 256 },
        NAttribute{ "$VOLUME_INFORMATION", 0x70, IN_RECORD, 12, 12 },
        NAttribute{ "$DATA", 0x80, 0, 0, ANY },
        NAttribute{ "$INDEX_ROOT", 0x90, IN_RECORD, 0, ANY },
        NAttribute{ "$INDEX_ALLOCATION", 0xA0, ANYWHERE, 0, ANY },
        NAttribute{ "$BITMAP", 0xB0, ANYWHERE, 0, ANY },
        NAttribute{ "$REPARSE_POINT", 0xC0, ANYWHERE, 0, 16384 },
        NAttribute{ "$EA_INFORMATION", 0xD0, IN_RECORD, 8, 8 },
        NAttribute{ "$EA", 0xE0, 0, 0, 65536 },
        NAttribute{ "$LOGGED_UTILITY_STREAM", 0x100, ANYWHERE, 0, 65536 },
    };
    NByteBuilder out;
    for(const NAttribute& attribute : ATTRIBUTES)
    {
        NByteBuilder name;
        AddText(name, QLatin1StringView(attribute.name));
        name.Pad(NAME_SIZE);
        out.AddBytes(name.GetBytes());
        out.AddLe(attribute.kind);
        out.AddLe(quint64{ 0 }); // how to show and to sort them
        out.AddLe(attribute.flags);
        out.AddLe(attribute.minSize);
        out.AddLe(attribute.maxSize);
    }
    out.Pad(TABLE_SIZE);
    return out.GetBytes();
}

NNtfsLayout::NBytes NNtfsLayout::MakeLetters()
{
    constexpr uint COUNT = 0x10000;
    constexpr uint ASCII_END = 0x80;
    NByteBuilder out;
    for(uint code = 0; code < COUNT; code++)
    {
        const char32_t upper = QChar::toUpper(static_cast<char32_t>(code));
        // Letters that only become an English one this way would make different names equal.
        const bool isUsed = upper < COUNT && (upper >= ASCII_END || code < ASCII_END);
        out.AddLe(static_cast<quint16>(isUsed ? upper : code));
    }
    return out.GetBytes();
}

void NNtfsLayout::MakeLayout()
{
    constexpr quint8 EMPTY_LOG = 0xFF;
    constexpr quint64 COPY_SIZE = 4 * NNtfsRecord::SIZE;
    const NBytes table = MakeTable();
    const NBytes boot = MakeBoot();
    const auto add = [this](const NPlace& place, const NBytes& data)
    {
        this->layout.AddZeros(place.start * CLUSTER_SIZE - this->layout.GetSize());
        this->layout.AddData(data);
    };
    add(this->files[BOOT].data, boot);
    add(this->files[TABLE_COPY].data, { table.begin(), table.begin() + static_cast<ptrdiff_t>(COPY_SIZE) });
    add(this->files[LOG].data, NBytes(static_cast<size_t>(this->files[LOG].data.size), EMPTY_LOG));
    add(this->files[KINDS].data, MakeKinds());
    add(this->files[LETTERS].data, this->letters);
    add(this->files[SECURITY].data, MakeSecurity());
    add(this->tableBitmap, MakeTableBitmap());
    add(this->files[TABLE].data, table);
    for(const NFile& file : this->files)
    {
        if(file.indexPlace.size > 0)
        {
            add(file.indexPlace, file.index->GetBlocks());
        }
        if(file.bitmapPlace.size > 0)
        {
            NBytes bitmap(static_cast<size_t>(file.bitmapPlace.size));
            SetBits(bitmap, 0, file.indexPlace.count);
            add(file.bitmapPlace, bitmap);
        }
    }
    for(const NFile& file : this->files)
    {
        if(file.size > 0)
        {
            this->layout.Align(CLUSTER_SIZE);
            this->layout.AddFile(*file.node->item);
        }
    }
    add(this->files[BITMAP].data, MakeBitmap());
    const quint64 clusterEnd = this->clusterCount * CLUSTER_SIZE;
    const quint64 wantedEnd = this->wantedSize / SECTOR_SIZE * SECTOR_SIZE;
    this->layout.AddZeros(std::max(clusterEnd + SECTOR_SIZE, wantedEnd) - SECTOR_SIZE - this->layout.GetSize());
    this->layout.AddData(boot); // a copy in a sector that does not belong to any cluster
}

}
