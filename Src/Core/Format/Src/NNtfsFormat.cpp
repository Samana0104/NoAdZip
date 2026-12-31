#include "NNtfsFormat.h"

#include <QtEndian>

#include "NBlockSource.h"
#include "NByteParser.h"
#include "NLznt1Block.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NRunSource.h"
#include "NTimeDecoder.h"
#include "NVolumeTree.h"
#include "NWimResource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BOOT_SIZE = 512;
constexpr quint64 SECTOR = 512; // the last bytes of each sector in a record are kept somewhere else
constexpr quint64 REFERENCE_MASK = (1ULL << 48) - 1;
constexpr quint64 ROOT = 5;
constexpr quint64 FIRST_USER_RECORD = 24; // the records before are for the file system
constexpr size_t MAX_RUNS = 4 * 1024 * 1024;

constexpr quint32 KIND_INFORMATION = 0x10;
constexpr quint32 KIND_NAME = 0x30;
constexpr quint32 KIND_DATA = 0x80;
constexpr quint32 KIND_REPARSE = 0xC0;
constexpr quint32 KIND_END = 0xFFFFFFFF;

constexpr quint16 RECORD_IN_USE = 1;
constexpr quint16 RECORD_DIRECTORY = 2;
constexpr quint16 DATA_PACKED = 0x0001;
constexpr quint16 DATA_ENCRYPTED = 0x4000;

constexpr quint32 TAG_JUNCTION = 0xA0000003;
constexpr quint32 TAG_SYMLINK = 0xA000000C;
constexpr quint32 TAG_UNIX_SYMLINK = 0xA000001D;
constexpr quint32 TAG_PACKED = 0x80000017; // packed by "compact /exe", the data is in another stream

// The data of a file or of one of its named streams. Large ones are described by several records.
struct NStream
{
    bool isKnown = false;
    bool isResident = false; // the data is in the record itself
    QByteArray data;
    quint16 flags = 0;
    unsigned unitBits = 0; // of packed data
    quint64 size = 0;
    quint64 validSize = 0;                          // the rest was never written, and is zero
    std::map<quint64, std::vector<NDataRun>> parts; // by the first cluster

    [[nodiscard]] std::vector<NDataRun> GetRuns() const
    {
        std::vector<NDataRun> runs;
        for(const auto& [first, part] : this->parts)
        {
            runs.insert(runs.end(), part.begin(), part.end());
        }
        return runs;
    }
};

struct NRecord
{
    bool isUsed = false;
    bool isDirectory = false;
    quint64 modified = 0;
    struct NName
    {
        quint64 parent;
        QString name;
    };
    std::vector<NName> names;
    NStream content;
    NStream packedContent; // for TAG_PACKED
    QByteArray reparse;
};

// Files that NTFS packs itself, in units of some clusters. A unit that needs all of its clusters is not packed.
NSourcePtr OpenPacked(const NFileReaderPtr& file, const std::vector<NDataRun>& runs, quint64 unitSize, quint64 size)
{
    constexpr quint64 UNITS_PER_BLOCK = 16;
    const quint64 blockSize = unitSize * UNITS_PER_BLOCK;
    struct NUnit
    {
        std::vector<NDataRun> runs; // only what is stored
        quint64 storedSize = 0;
    };
    const auto units = std::make_shared<std::vector<NUnit>>();
    quint64 filled = unitSize;
    for(NDataRun run : runs)
    {
        while(run.size > 0)
        {
            if(filled == unitSize)
            {
                if(units->size() * unitSize >= size)
                {
                    break;
                }
                units->emplace_back();
                filled = 0;
            }
            const quint64 count = std::min(run.size, unitSize - filled);
            if(run.offset)
            {
                units->back().runs.push_back({ run.offset, count });
                units->back().storedSize += count;
                *run.offset += count;
            }
            run.size -= count;
            filled += count;
        }
    }
    if(units->size() * unitSize < size)
    {
        ThrowDamaged();
    }
    return std::make_unique<NBlockSource>((size + blockSize - 1) / blockSize, blockSize, [file, units, unitSize, blockSize, size](quint64 index)
                                          {
                                              NBlockSource::NBlock block(static_cast<size_t>(std::min(blockSize, size - index * blockSize)));
                                              for(quint64 pos = 0; pos < block.size(); pos += unitSize)
                                              {
                                                  const NUnit& unit = (*units)[static_cast<size_t>((index * blockSize + pos) / unitSize)];
                                                  const std::span<quint8> out = std::span(block).subspan(static_cast<size_t>(pos), static_cast<size_t>(std::min(unitSize, block.size() - pos)));
                                                  const QByteArray data = NRunSource::ReadAll(file, unit.runs, unitSize);
                                                  const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
                                                  if(unit.storedSize == unitSize)
                                                  {
                                                      std::ranges::copy(bytes.first(out.size()), out.begin());
                                                  }
                                                  else if(unit.storedSize > 0)
                                                  {
                                                      NLznt1Block::Unpack(bytes, out);
                                                  }
                                              }
                                              return block;
                                          });
}

class NNtfsParser final
{
public:
    explicit NNtfsParser(NFileReaderPtr file)
        : file(std::move(file))
    {
        constexpr quint8 MAX_PLAIN_COUNT = 0x80; // larger values are negative exponents
        NByteParser boot(this->file->ReadBlock(0, BOOT_SIZE));
        boot.Seek(11);
        const quint64 sectorSize = boot.ReadLe16();
        const quint8 sectors = boot.ReadU8();
        const quint64 sectorCount = sectors > MAX_PLAIN_COUNT ? 1ULL << std::min(256 - sectors, 31) : sectors;
        this->clusterSize = sectorSize * sectorCount;
        boot.Seek(48);
        this->tableCluster = boot.ReadLe64();
        boot.Seek(64);
        const quint8 recordClusters = boot.ReadU8();
        this->recordSize = recordClusters >= MAX_PLAIN_COUNT ? 1ULL << std::min(256 - recordClusters, 31) : recordClusters * this->clusterSize;
        const bool isPlausible = std::has_single_bit(sectorSize) && sectorSize >= SECTOR && std::has_single_bit(this->clusterSize) && this->clusterSize <= 2 * 1024 * 1024 && std::has_single_bit(this->recordSize) && this->recordSize >= SECTOR && this->recordSize <= 64 * 1024;
        if(!isPlausible || this->tableCluster > this->file->GetSize() / this->clusterSize)
        {
            ThrowDamaged();
        }
    }

    NArchiveReaderPtr Parse()
    {
        ReadTable();
        NVolumeTree tree;
        for(auto& [number, record] : this->records)
        {
            if(record.isUsed && (number >= FIRST_USER_RECORD || number == ROOT))
            {
                AddRecord(tree, number, record);
            }
        }
        auto reader = std::make_unique<NPackedReader>();
        tree.AddTo(*reader, ROOT);
        return reader;
    }

private:
    // Reads all records. The table is a file itself, and its first record tells where the rest is.
    void ReadTable()
    {
        ReadRecord(0, this->file->ReadBlock(this->tableCluster * this->clusterSize, this->recordSize));
        const quint64 count = this->records[0].content.size / this->recordSize;
        NFileReaderPtr table;
        for(quint64 number = 1; number < count; number++)
        {
            const quint64 offset = number * this->recordSize;
            if(!table || offset + this->recordSize > table->GetSize())
            {
                // The records so far can hold more parts of the table.
                std::vector<NExtent> extents;
                for(const NDataRun& run : this->records[0].content.GetRuns())
                {
                    extents.push_back({ run.offset.value_or(0), run.size });
                }
                table = std::make_shared<NFileReader>(this->file, extents);
            }
            if(this->buffer.isEmpty() || offset < this->bufferOffset || offset + this->recordSize > this->bufferOffset + static_cast<quint64>(this->buffer.size()))
            {
                constexpr size_t BUFFER_SIZE = 1024 * 1024;
                this->buffer = table->Peek(offset, BUFFER_SIZE);
                this->bufferOffset = offset;
            }
            const QByteArray data = this->buffer.mid(static_cast<qsizetype>(offset - this->bufferOffset), static_cast<qsizetype>(this->recordSize));
            if(static_cast<quint64>(data.size()) < this->recordSize)
            {
                ThrowDamaged();
            }
            if(data.startsWith("FILE"))
            {
                ReadRecord(number, data);
            }
        }
    }

    void ReadRecord(quint64 number, QByteArray data)
    {
        NByteParser parser(data);
        if(parser.ReadLe32() != 0x454C4946) // "FILE"
        {
            ThrowDamaged();
        }
        const quint16 fixOffset = parser.ReadLe16();
        const quint16 fixCount = parser.ReadLe16();
        parser.Seek(20);
        const quint16 firstAttribute = parser.ReadLe16();
        const quint16 flags = parser.ReadLe16();
        const quint64 usedSize = parser.ReadLe32();
        parser.Skip(sizeof(quint32));
        const quint64 base = parser.ReadLe64() & REFERENCE_MASK;
        if((flags & RECORD_IN_USE) == 0)
        {
            return;
        }
        if(fixCount != this->recordSize / SECTOR + 1 || fixOffset + fixCount * sizeof(quint16) > this->recordSize || usedSize > this->recordSize)
        {
            ThrowDamaged();
        }
        for(qsizetype index = 1; index < fixCount; index++)
        {
            char* end = data.data() + index * static_cast<qsizetype>(SECTOR) - sizeof(quint16);
            if(std::memcmp(end, data.constData() + fixOffset, sizeof(quint16)) != 0)
            {
                ThrowDamaged();
            }
            std::memcpy(end, data.constData() + fixOffset + index * static_cast<qsizetype>(sizeof(quint16)), sizeof(quint16));
        }

        // Files with many attributes have more records, which belong to the first one.
        NRecord& record = this->records[base == 0 ? number : base];
        if(base == 0)
        {
            record.isUsed = true;
            record.isDirectory = (flags & RECORD_DIRECTORY) != 0;
        }
        NByteParser attributes(data.first(static_cast<qsizetype>(usedSize)));
        attributes.Seek(firstAttribute);
        while(attributes.GetLeft() >= sizeof(quint32))
        {
            const quint64 start = attributes.GetPos();
            const quint32 kind = attributes.ReadLe32();
            if(kind == KIND_END)
            {
                break;
            }
            const quint32 size = attributes.ReadLe32();
            attributes.Seek(start);
            if(size < 24)
            {
                ThrowDamaged();
            }
            ReadAttribute(record, kind, attributes.ReadBytes(size));
        }
    }

    void ReadAttribute(NRecord& record, quint32 kind, const QByteArray& data)
    {
        NByteParser parser(data);
        parser.Seek(8);
        const bool isResident = parser.ReadU8() == 0;
        const quint8 nameLetters = parser.ReadU8();
        const quint16 nameOffset = parser.ReadLe16();
        const quint16 flags = parser.ReadLe16();
        QByteArray value;
        if(isResident)
        {
            parser.Seek(16);
            const quint32 valueSize = parser.ReadLe32();
            parser.Seek(parser.ReadLe16());
            value = parser.ReadBytes(valueSize);
        }
        if(kind == KIND_DATA)
        {
            NByteParser nameParser(data);
            nameParser.Seek(nameOffset);
            const QString name = NNameDecoder::DecodeUtf16(nameParser.ReadBytes(nameLetters * sizeof(quint16)));
            const bool isPackedContent = name == QLatin1StringView("WofCompressedData");
            if(name.isEmpty() || isPackedContent)
            {
                NStream& stream = isPackedContent ? record.packedContent : record.content;
                stream.isKnown = true;
                stream.isResident = isResident;
                stream.flags = flags;
                if(isResident)
                {
                    stream.data = value;
                    stream.size = static_cast<quint64>(value.size());
                }
                else
                {
                    ReadRuns(stream, data);
                }
            }
        }
        else if(kind == KIND_INFORMATION)
        {
            NByteParser fields(value);
            fields.Skip(sizeof(quint64));
            record.modified = fields.ReadLe64();
        }
        else if(kind == KIND_NAME)
        {
            constexpr quint8 DOS_NAME = 2; // a second, short name
            NByteParser fields(value);
            const quint64 parent = fields.ReadLe64() & REFERENCE_MASK;
            fields.Seek(64);
            const quint8 letters = fields.ReadU8();
            const quint8 nameSpace = fields.ReadU8();
            const QString name = NNameDecoder::DecodeUtf16(fields.ReadBytes(letters * sizeof(quint16)));
            if(nameSpace != DOS_NAME)
            {
                record.names.push_back({ parent, name });
            }
        }
        else if(kind == KIND_REPARSE)
        {
            constexpr quint64 MAX_REPARSE_SIZE = 64 * 1024;
            if(!isResident)
            {
                NStream stream;
                ReadRuns(stream, data);
                std::vector<NDataRun> runs = stream.GetRuns();
                NRunSource::Cut(runs, std::min(stream.size, MAX_REPARSE_SIZE));
                value = NRunSource::ReadAll(this->file, runs, MAX_REPARSE_SIZE);
            }
            record.reparse = value;
        }
    }

    // The clusters of an attribute: a byte with two sizes, then the number of clusters, and the distance from the last ones
    void ReadRuns(NStream& stream, const QByteArray& data)
    {
        NByteParser parser(data);
        parser.Seek(16);
        const quint64 firstCluster = parser.ReadLe64();
        parser.Skip(sizeof(quint64));
        const quint16 runsOffset = parser.ReadLe16();
        const quint16 unitBits = parser.ReadLe16();
        parser.Skip(sizeof(quint32) + sizeof(quint64));
        if(firstCluster == 0)
        {
            stream.size = parser.ReadLe64();
            stream.validSize = parser.ReadLe64();
            stream.unitBits = unitBits;
        }
        const quint64 maxCluster = this->file->GetSize() / this->clusterSize;
        std::vector<NDataRun>& runs = stream.parts[firstCluster];
        runs.clear();
        parser.Seek(runsOffset);
        qint64 cluster = 0;
        for(quint8 sizes = parser.ReadU8(); sizes != 0; sizes = parser.ReadU8())
        {
            const quint64 count = ReadNumber(parser, sizes & 0x0F, false);
            const unsigned offsetSize = sizes >> 4;
            NDataRun run;
            if(count == 0 || count > (1ULL << 48))
            {
                ThrowDamaged();
            }
            run.size = count * this->clusterSize;
            if(offsetSize > 0)
            {
                cluster += static_cast<qint64>(ReadNumber(parser, offsetSize, true));
                if(cluster < 0 || static_cast<quint64>(cluster) > maxCluster)
                {
                    ThrowDamaged();
                }
                run.offset = static_cast<quint64>(cluster) * this->clusterSize;
            }
            if(++this->runCount > MAX_RUNS)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            runs.push_back(run);
        }
    }

    static quint64 ReadNumber(NByteParser& parser, unsigned size, bool isSigned)
    {
        if(size > sizeof(quint64))
        {
            ThrowDamaged();
        }
        quint64 value = 0;
        for(unsigned index = 0; index < size; index++)
        {
            value |= quint64{ parser.ReadU8() } << (index * 8);
        }
        const unsigned bits = size * 8;
        if(isSigned && bits > 0 && bits < 64 && (value >> (bits - 1)) != 0)
        {
            value |= ~quint64{ 0 } << bits;
        }
        return value;
    }

    void AddRecord(NVolumeTree& tree, quint64 number, NRecord& record)
    {
        NVolumeTree::NNode& node = tree.GetNode(number);
        node.entry.modified = NTimeDecoder::FromFileTime(record.modified);
        node.entry.isDirectory = record.isDirectory;
        for(const NRecord::NName& name : record.names)
        {
            if(number != ROOT)
            {
                tree.AddName(name.parent, number, name.name);
            }
        }
        const QByteArray interixLink("IntxLNK\1", 8); // how ntfs-3g and old Unix tools of Windows store links
        const quint32 tag = record.reparse.size() >= 4 ? qFromLittleEndian<quint32>(record.reparse.constData()) : 0;
        if(tag == TAG_SYMLINK || tag == TAG_JUNCTION || tag == TAG_UNIX_SYMLINK)
        {
            node.entry.isDirectory = false;
            node.entry.linkTarget = ReadLinkTarget(record.reparse, tag);
        }
        else if(record.content.data.startsWith(interixLink))
        {
            node.entry.linkTarget = NNameDecoder::DecodeUtf16(record.content.data.sliced(interixLink.size()));
        }
        else if(!record.isDirectory && record.content.size > 0)
        {
            node.entry.size = static_cast<qint64>(record.content.size);
            node.open = tag == TAG_PACKED ? MakePackedOpener(record) : MakeOpener(std::move(record.content));
        }
    }

    static QString ReadLinkTarget(const QByteArray& reparse, quint32 tag)
    {
        constexpr quint64 HEADER_SIZE = 8;
        NByteParser parser(reparse);
        parser.Skip(HEADER_SIZE);
        if(tag == TAG_UNIX_SYMLINK)
        {
            parser.Skip(sizeof(quint32)); // version
            return QString::fromUtf8(parser.ReadBytes(parser.GetLeft()));
        }
        const quint16 fullOffset = parser.ReadLe16();
        const quint16 fullSize = parser.ReadLe16();
        const quint16 shownOffset = parser.ReadLe16();
        const quint16 shownSize = parser.ReadLe16();
        const quint64 textStart = parser.GetPos() + (tag == TAG_SYMLINK ? sizeof(quint32) : 0);
        parser.Seek(textStart + (shownSize > 0 ? shownOffset : fullOffset));
        QString target = NNameDecoder::DecodeUtf16(parser.ReadBytes(shownSize > 0 ? shownSize : fullSize));
        target.replace(QLatin1Char('\\'), QLatin1Char('/'));
        return target;
    }

    NPackedReader::NOpenStream MakeOpener(NStream stream) const
    {
        if(stream.isResident)
        {
            return [data = stream.data]
            {
                NSourcePtr source = std::make_unique<NMemorySource>(data);
                return source;
            };
        }
        const auto shared = std::make_shared<const NStream>(std::move(stream));
        return [file = this->file, shared, clusterSize = this->clusterSize]
        {
            constexpr unsigned MAX_UNIT_BITS = 8;
            if((shared->flags & DATA_ENCRYPTED) != 0)
            {
                ThrowUnsupported(QStringLiteral("NTFS EFS"));
            }
            std::vector<NDataRun> runs = shared->GetRuns();
            NSourcePtr source;
            if((shared->flags & DATA_PACKED) != 0)
            {
                if(shared->unitBits == 0 || shared->unitBits > MAX_UNIT_BITS)
                {
                    ThrowDamaged();
                }
                source = OpenPacked(file, runs, clusterSize << shared->unitBits, shared->size);
            }
            else
            {
                const quint64 validSize = std::min(shared->validSize, shared->size);
                NRunSource::Cut(runs, validSize);
                runs.push_back({ std::nullopt, shared->size - validSize });
                source = std::make_unique<NRunSource>(file, std::move(runs));
            }
            return source;
        };
    }

    // The packed stream has the same form as a file in a WIM image.
    NPackedReader::NOpenStream MakePackedOpener(const NRecord& record) const
    {
        constexpr quint64 METHOD_OFFSET = 20; // after the header and the version of the driver
        NByteParser parser(record.reparse);
        parser.Seek(METHOD_OFFSET);
        const quint32 method = parser.ReadLe32();
        std::vector<NDataRun> runs = record.packedContent.GetRuns();
        return [file = this->file, method, size = record.content.size, stream = record.packedContent, runs = std::move(runs)]() mutable
        {
            constexpr std::array<NWimPacking, 4> PACKINGS{ { { NWimMethod::XPRESS, 4096 }, { NWimMethod::LZX, 32768 }, { NWimMethod::XPRESS, 8192 }, { NWimMethod::XPRESS, 16384 } } };
            if(method >= PACKINGS.size())
            {
                ThrowUnsupported(QStringLiteral("NTFS WOF"));
            }
            if(!stream.isKnown || stream.isResident)
            {
                ThrowDamaged();
            }
            std::vector<NExtent> extents;
            for(const NDataRun& run : runs)
            {
                extents.push_back({ run.offset.value_or(0), run.size });
            }
            NWimResource resource;
            resource.packedSize = stream.size;
            resource.size = size;
            resource.flags = NWimResource::FLAG_PACKED;
            NSourcePtr source = NWimSource::OpenParallel(std::make_shared<NFileReader>(file, extents), resource, PACKINGS[method]);
            return source;
        };
    }

    NFileReaderPtr file;
    quint64 clusterSize = 0;
    quint64 recordSize = 0;
    quint64 tableCluster = 0;
    std::map<quint64, NRecord> records; // by their number
    QByteArray buffer;                  // the part of the table that is read
    quint64 bufferOffset = 0;
    size_t runCount = 0;
};

}

QStringList NNtfsFormat::GetSuffixes() const
{
    return { QStringLiteral("ntfs"), QStringLiteral("img") };
}

bool NNtfsFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray boot = file.Peek(0, BOOT_SIZE);
    const bool isMatch = boot.size() == static_cast<qsizetype>(BOOT_SIZE) && boot.sliced(3, 8) == "NTFS    " && boot.endsWith("\x55\xAA");
    return isMatch;
}

NArchiveReaderPtr NNtfsFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NNtfsParser(file).Parse();
    return reader;
}

}
