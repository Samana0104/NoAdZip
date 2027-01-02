#include "NVhdxImage.h"

#include <QUuid>

#include "NByteParser.h"
#include "NCrc32c.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NVirtualDisk.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MEGABYTE = 1024 * 1024;
constexpr quint64 PAGE_SIZE = 4096;
constexpr quint64 MAX_TABLE_SIZE = 512 * MEGABYTE;

[[nodiscard]] QUuid ReadId(NByteParser& parser)
{
    const quint32 first = parser.ReadLe32();
    const quint16 second = parser.ReadLe16();
    const quint16 third = parser.ReadLe16();
    std::array<quint8, 8> rest;
    std::ranges::generate(rest, [&parser]
                          {
                              return parser.ReadU8();
                          });
    return { first, second, third, rest[0], rest[1], rest[2], rest[3], rest[4], rest[5], rest[6], rest[7] };
}

// The sum is behind the mark, and counts as zero.
[[nodiscard]] bool HasSum(QByteArray bytes)
{
    constexpr qsizetype SUM_OFFSET = 4;
    const quint32 sum = qFromLittleEndian<quint32>(bytes.constData() + SUM_OFFSET);
    std::memset(bytes.data() + SUM_OFFSET, 0, sizeof(quint32));
    return IS_FUZZING || NCrc32c::Get(bytes) == sum;
}

struct NHead
{
    quint64 number = 0; // The higher one counts.
    QUuid logId;
    NExtent log;
};

[[nodiscard]] NHead ReadHead(const NFileReader& file)
{
    constexpr std::array<quint64, 2> PLACES{ 64 * 1024, 128 * 1024 };
    constexpr quint64 IDS_SIZE = 32;
    std::optional<NHead> best;
    for(const quint64 place : PLACES)
    {
        const QByteArray bytes = file.ReadBlock(place, PAGE_SIZE);
        if(!bytes.startsWith("head") || !HasSum(bytes))
        {
            continue;
        }
        NByteParser fields(bytes);
        fields.Skip(2 * sizeof(quint32));
        NHead head;
        head.number = fields.ReadLe64();
        fields.Skip(IDS_SIZE);
        head.logId = ReadId(fields);
        fields.Skip(2 * sizeof(quint16)); // versions
        head.log.size = fields.ReadLe32();
        head.log.offset = fields.ReadLe64();
        if(!best || head.number > best->number)
        {
            best = head;
        }
    }
    if(!best)
    {
        ThrowDamaged();
    }
    return *best;
}

// Changes that are only in the log, because the program did not end well
class NLog final
{
public:
    NLog(const NFileReader& file, const NHead& head)
        : id(head.logId)
    {
        constexpr quint64 MAX_LOG_SIZE = 256 * MEGABYTE;
        if(head.log.size == 0 || head.log.size % PAGE_SIZE != 0 || head.log.size > MAX_LOG_SIZE)
        {
            ThrowDamaged();
        }
        this->bytes = file.ReadBlock(head.log.offset, head.log.size);
        this->bytes += this->bytes; // It is a ring.
        this->size = head.log.size;
    }

    // Returns the file with the changes.
    [[nodiscard]] NFileReaderPtr Apply(const NFileReaderPtr& file)
    {
        for(const NRecord& record : FindRecords())
        {
            Collect(record);
        }
        quint64 end = file->GetSize();
        if(!this->pages->empty())
        {
            end = std::max(end, this->pages->rbegin()->first + PAGE_SIZE);
        }
        const auto read = [file, pages = this->pages, end](quint64 offset, quint8* out, size_t wanted)
        {
            const size_t count = static_cast<size_t>(std::min<quint64>(wanted, end - std::min(offset, end)));
            const size_t known = file->ReadAt(offset, out, count);
            std::memset(out + known, 0, count - known);
            for(auto page = pages->lower_bound(offset / PAGE_SIZE * PAGE_SIZE); page != pages->end() && page->first < offset + count; ++page)
            {
                const quint64 from = std::max(page->first, offset);
                const quint64 to = std::min(page->first + PAGE_SIZE, offset + count);
                std::memcpy(out + (from - offset), page->second.constData() + (from - page->first), to - from);
            }
            return count;
        };
        NFileReaderPtr view = std::make_shared<NFileReader>(file, end, read);
        return view;
    }

private:
    struct NRecord
    {
        quint64 start = 0;
        quint64 size = 0;
        quint64 first = 0; // where the changes start that are not in the file yet
        quint64 number = 0;
        quint32 count = 0;
    };

    [[nodiscard]] std::optional<NRecord> ReadRecord(quint64 start) const
    {
        constexpr quint64 HEAD_SIZE = 64;
        NByteParser fields(this->bytes.sliced(static_cast<qsizetype>(start), HEAD_SIZE));
        if(fields.ReadBytes(4) != "loge")
        {
            return std::nullopt;
        }
        fields.Skip(sizeof(quint32));
        NRecord record;
        record.start = start;
        record.size = fields.ReadLe32();
        record.first = fields.ReadLe32();
        record.number = fields.ReadLe64();
        record.count = fields.ReadLe32();
        fields.Skip(sizeof(quint32));
        const bool isValid = ReadId(fields) == this->id && record.size >= PAGE_SIZE && record.size % PAGE_SIZE == 0 && record.size <= this->size && record.count <= record.size / DESCRIPTOR_SIZE && HasSum(this->bytes.sliced(static_cast<qsizetype>(start), static_cast<qsizetype>(record.size)));
        return isValid ? std::optional(record) : std::nullopt;
    }

    // The newest run of records that follow each other, from the first one that still counts
    [[nodiscard]] std::vector<NRecord> FindRecords() const
    {
        std::vector<NRecord> best;
        quint64 start = 0;
        while(start < this->size)
        {
            std::vector<NRecord> run;
            quint64 pos = start;
            quint64 total = 0;
            std::optional<NRecord> record = ReadRecord(pos);
            while(record && total + record->size <= this->size && (run.empty() || record->number == run.back().number + 1))
            {
                run.push_back(*record);
                total += record->size;
                pos = (pos + record->size) % this->size;
                record = ReadRecord(pos);
            }
            start += std::max(total, PAGE_SIZE);
            if(run.empty() || (!best.empty() && best.back().number >= run.back().number))
            {
                continue;
            }
            const auto first = std::ranges::find(run, run.back().first, &NRecord::start);
            if(first != run.end())
            {
                best.assign(first, run.end());
            }
        }
        return best;
    }

    void Collect(const NRecord& record)
    {
        constexpr quint64 HEAD_SIZE = 64;
        constexpr quint64 START_SIZE = 8; // of a page, which is in the description because of the mark
        constexpr quint64 REST_SIZE = 4;
        constexpr quint64 MAX_PAGES = 256 * 1024;
        NByteParser fields(this->bytes.sliced(static_cast<qsizetype>(record.start), static_cast<qsizetype>(record.size)));
        quint64 dataPos = (HEAD_SIZE + record.count * DESCRIPTOR_SIZE + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
        for(quint32 index = 0; index < record.count; index++)
        {
            fields.Seek(HEAD_SIZE + index * DESCRIPTOR_SIZE);
            const QByteArray mark = fields.ReadBytes(4);
            if(mark == "zero")
            {
                fields.Skip(sizeof(quint32));
                const quint64 count = fields.ReadLe64() / PAGE_SIZE;
                const quint64 offset = fields.ReadLe64();
                if(offset % PAGE_SIZE != 0 || count > MAX_PAGES - std::min<quint64>(this->pages->size(), MAX_PAGES))
                {
                    ThrowDamaged();
                }
                for(quint64 page = 0; page < count; page++)
                {
                    (*this->pages)[offset + page * PAGE_SIZE] = QByteArray(PAGE_SIZE, '\0');
                }
                continue;
            }
            if(mark != "desc")
            {
                ThrowDamaged();
            }
            const QByteArray rest = fields.ReadBytes(REST_SIZE);
            const QByteArray start = fields.ReadBytes(START_SIZE);
            const quint64 offset = fields.ReadLe64();
            fields.Seek(dataPos);
            const QByteArray page = fields.ReadBytes(PAGE_SIZE);
            dataPos += PAGE_SIZE;
            if(offset % PAGE_SIZE != 0 || !page.startsWith("data"))
            {
                ThrowDamaged();
            }
            (*this->pages)[offset] = start + page.sliced(START_SIZE, PAGE_SIZE - START_SIZE - REST_SIZE) + rest;
        }
    }

    static constexpr quint64 DESCRIPTOR_SIZE = 32;

    QUuid id;
    QByteArray bytes;
    quint64 size = 0;
    std::shared_ptr<std::map<quint64, QByteArray>> pages = std::make_shared<std::map<quint64, QByteArray>>();
};

[[nodiscard]] QHash<QUuid, NExtent> ReadRegions(const NFileReader& file)
{
    constexpr std::array<quint64, 2> PLACES{ 192 * 1024, 256 * 1024 };
    constexpr quint64 TABLE_SIZE = 64 * 1024;
    constexpr quint32 MAX_COUNT = 2047;
    QHash<QUuid, NExtent> regions;
    for(const quint64 place : PLACES)
    {
        const QByteArray bytes = file.ReadBlock(place, TABLE_SIZE);
        if(!bytes.startsWith("regi") || !HasSum(bytes))
        {
            continue;
        }
        NByteParser fields(bytes);
        fields.Skip(2 * sizeof(quint32));
        const quint32 count = std::min(fields.ReadLe32(), MAX_COUNT);
        fields.Skip(sizeof(quint32));
        for(quint32 index = 0; index < count; index++)
        {
            const QUuid id = ReadId(fields);
            const quint64 offset = fields.ReadLe64();
            const quint64 size = fields.ReadLe32();
            fields.Skip(sizeof(quint32));
            regions.insert(id, { offset, size });
        }
        break;
    }
    return regions;
}

// What the disk is like
struct NValues
{
    quint64 blockSize = 0;
    quint64 size = 0;
    quint64 sectorSize = 0;
    bool hasBase = false;
    QString baseName;
};

[[nodiscard]] QString ReadBaseName(const QByteArray& bytes)
{
    constexpr quint64 ID_SIZE = 16;
    constexpr quint64 ITEM_SIZE = 12;
    NByteParser fields(bytes);
    fields.Skip(ID_SIZE + sizeof(quint16));
    const quint16 count = fields.ReadLe16();
    QString name;
    for(quint16 index = 0; index < count; index++)
    {
        fields.Seek(ID_SIZE + sizeof(quint32) + index * ITEM_SIZE);
        const quint32 keyStart = fields.ReadLe32();
        const quint32 valueStart = fields.ReadLe32();
        const quint16 keySize = fields.ReadLe16();
        const quint16 valueSize = fields.ReadLe16();
        const auto readText = [&fields](quint32 start, quint16 size)
        {
            fields.Seek(start);
            QString text(size / 2, QLatin1Char(' '));
            for(QChar& letter : text)
            {
                letter = QChar(fields.ReadLe16());
            }
            return text;
        };
        const QString key = readText(keyStart, keySize);
        if(key == QLatin1StringView("relative_path") || (name.isEmpty() && key == QLatin1StringView("absolute_win32_path")))
        {
            name = readText(valueStart, valueSize);
        }
    }
    return name;
}

[[nodiscard]] NValues ReadValues(const NFileReader& file, const NExtent& region)
{
    static const QUuid BLOCK_ID(QStringLiteral("{CAA16737-FA36-4D43-B3B6-33F0AA44E76B}"));
    static const QUuid SIZE_ID(QStringLiteral("{2FA54224-CD1B-4876-B211-5DBED83BF4B8}"));
    static const QUuid SECTOR_ID(QStringLiteral("{8141BF1D-A96F-4709-BA47-F233A8FAAB5F}"));
    static const QUuid BASE_ID(QStringLiteral("{A8D35F2D-B30B-454D-ABF7-D3D84834AB0C}"));
    constexpr quint64 TABLE_SIZE = 64 * 1024;
    constexpr quint64 HEAD_REST = 20;
    constexpr quint32 HAS_BASE = 2;
    constexpr quint16 MAX_COUNT = 2047;
    NByteParser table(file.ReadBlock(region.offset, TABLE_SIZE));
    if(table.ReadBytes(8) != "metadata")
    {
        ThrowDamaged();
    }
    table.Skip(sizeof(quint16));
    const quint16 count = std::min(table.ReadLe16(), MAX_COUNT);
    table.Skip(HEAD_REST);
    NValues values;
    for(quint16 index = 0; index < count; index++)
    {
        const QUuid id = ReadId(table);
        const quint32 offset = table.ReadLe32();
        const quint32 size = table.ReadLe32();
        table.Skip(2 * sizeof(quint32));
        const QByteArray bytes = size <= MEGABYTE ? file.ReadBlock(region.offset + offset, size) : QByteArray();
        NByteParser fields(bytes);
        if(id == BLOCK_ID)
        {
            values.blockSize = fields.ReadLe32();
            values.hasBase = (fields.ReadLe32() & HAS_BASE) != 0;
        }
        else if(id == SIZE_ID)
        {
            values.size = fields.ReadLe64();
        }
        else if(id == SECTOR_ID)
        {
            values.sectorSize = fields.ReadLe32();
        }
        else if(id == BASE_ID)
        {
            values.baseName = ReadBaseName(bytes);
        }
    }
    return values;
}

// Adds a block of which only some sectors are in this file.
void AddSectors(NDiskMap& map, const QByteArray& bits, quint64 firstSector, quint64 sectorSize, quint64 offset, quint64 count)
{
    for(quint64 sector = 0; sector * sectorSize < count; sector++)
    {
        const quint64 bit = firstSector + sector;
        const quint64 size = std::min(sectorSize, count - sector * sectorSize);
        if((static_cast<quint8>(bits[static_cast<qsizetype>(bit / 8)]) >> (bit % 8) & 1) != 0)
        {
            map.AddData(offset + sector * sectorSize, size);
        }
        else
        {
            map.AddBase(size);
        }
    }
}

}

bool NVhdxImage::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith("vhdxfile");
    return isMatch;
}

NDiskMap NVhdxImage::Read(const NFileReaderPtr& original, unsigned depth)
{
    enum class NState : quint8
    {
        MISSING = 0,
        UNDEFINED = 1,
        ZEROS = 2,
        UNMAPPED = 3,
        FULL = 6,
        PARTLY = 7
    };
    static const QUuid TABLE_ID(QStringLiteral("{2DC27766-F623-4200-9D64-115E9BFD4A08}"));
    static const QUuid VALUES_ID(QStringLiteral("{8B7CA206-4790-4B9A-B8FE-575F050F886E}"));
    constexpr quint64 SECTORS_PER_BITS = 1ULL << 23; // the sectors that one block of bits stands for
    constexpr quint64 STATE_MASK = 7;
    constexpr quint64 MAX_BLOCK_SIZE = 256 * MEGABYTE;
    constexpr quint64 BIG_SECTOR = 4096;
    const NHead head = ReadHead(*original);
    const NFileReaderPtr file = head.logId.isNull() ? original : NLog(*original, head).Apply(original);
    const QHash<QUuid, NExtent> regions = ReadRegions(*file);
    if(!regions.contains(TABLE_ID) || !regions.contains(VALUES_ID))
    {
        ThrowDamaged();
    }
    const NValues values = ReadValues(*file, regions.value(VALUES_ID));
    if(values.blockSize < MEGABYTE || values.blockSize > MAX_BLOCK_SIZE || (values.sectorSize != NVirtualDisk::SECTOR_SIZE && values.sectorSize != BIG_SECTOR))
    {
        ThrowDamaged();
    }
    const quint64 blockCount = NVirtualDisk::CountBlocks(values.size, values.blockSize);
    NDiskMap map(file, values.size);
    if(values.hasBase)
    {
        map.SetBase(NVirtualDisk::OpenBase(*original, values.baseName, depth));
    }
    // Behind the places of some blocks follows the place of the bits that tell which sectors of them are in this file.
    const quint64 perBits = SECTORS_PER_BITS * values.sectorSize / values.blockSize;
    const quint64 lastChunk = (blockCount - 1) / perBits;
    const quint64 entryCount = values.hasBase ? (lastChunk + 1) * (perBits + 1) : blockCount + lastChunk;
    const NExtent region = regions.value(TABLE_ID);
    if(entryCount * sizeof(quint64) > std::min(region.size, MAX_TABLE_SIZE))
    {
        ThrowDamaged();
    }
    const QByteArray table = file->ReadBlock(region.offset, entryCount * sizeof(quint64));
    const auto getEntry = [&table](quint64 index)
    {
        if(index * sizeof(quint64) >= static_cast<quint64>(table.size()))
        {
            ThrowDamaged();
        }
        return qFromLittleEndian<quint64>(table.constData() + index * sizeof(quint64));
    };
    QByteArray bits;
    quint64 bitsIndex = std::numeric_limits<quint64>::max();
    for(quint64 block = 0; block < blockCount; block++)
    {
        const quint64 chunk = block / perBits;
        const quint64 entry = getEntry(block + chunk);
        const quint64 offset = entry / MEGABYTE * MEGABYTE;
        const quint64 count = std::min(values.blockSize, map.Remaining());
        switch(static_cast<NState>(entry & STATE_MASK))
        {
        case NState::MISSING:
            map.AddBase(count);
            break;
        case NState::UNDEFINED:
        case NState::ZEROS:
        case NState::UNMAPPED:
            map.AddFill(count);
            break;
        case NState::FULL:
            map.AddData(offset, count);
            break;
        case NState::PARTLY:
            if(chunk != bitsIndex)
            {
                const quint64 bitsEntry = getEntry((chunk + 1) * (perBits + 1) - 1);
                bits = file->ReadBlock(bitsEntry / MEGABYTE * MEGABYTE, MEGABYTE);
                bitsIndex = chunk;
            }
            AddSectors(map, bits, (block % perBits) * (values.blockSize / values.sectorSize), values.sectorSize, offset, count);
            break;
        default:
            ThrowDamaged();
        }
    }
    return map;
}

}
