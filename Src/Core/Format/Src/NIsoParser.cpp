#include "NIsoParser.h"

#include <QStringDecoder>
#include <QTimeZone>

#include "NBlockSource.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_DESCRIPTORS = 64;
constexpr quint8 DESCRIPTOR_PRIMARY = 1;
constexpr quint8 DESCRIPTOR_SUPPLEMENTARY = 2;
constexpr quint8 DESCRIPTOR_END = 255;
constexpr qsizetype BLOCK_SIZE_POS = 128;
constexpr qsizetype ROOT_POS = 156;
constexpr qsizetype ESCAPE_POS = 88;

constexpr quint8 FLAG_DIRECTORY = 0x02;
constexpr quint8 FLAG_ASSOCIATED = 0x04;
constexpr quint8 FLAG_MORE_EXTENTS = 0x80;

constexpr int MAX_DEPTH = 256;
constexpr quint64 MAX_DIRECTORY_SIZE = 256ULL * 1024 * 1024;
constexpr quint64 RECORD_HEADER_SIZE = 33;

// Seven bytes: year since 1900, month, day, hour, minute, second, and the time zone in steps of 15 minutes
QDateTime ReadTime(NByteParser& parser)
{
    constexpr int FIRST_YEAR = 1900;
    constexpr int ZONE_STEP = 15 * 60;
    constexpr int MAX_ZONE = 14 * 60 * 60;
    const int year = FIRST_YEAR + parser.ReadU8();
    const int month = parser.ReadU8();
    const int day = parser.ReadU8();
    const int hour = parser.ReadU8();
    const int minute = parser.ReadU8();
    const int second = parser.ReadU8();
    const int zone = static_cast<qint8>(parser.ReadU8()) * ZONE_STEP;
    const QDate date(year, month, day);
    const QTime time(hour, minute, second);
    QDateTime result;
    if(date.isValid() && time.isValid())
    {
        result = QDateTime(date, time, QTimeZone::fromSecondsAheadOfUtc(qBound(-MAX_ZONE, zone, MAX_ZONE))).toLocalTime();
    }
    return result;
}

QString DecodeUtf16Be(const QByteArray& name)
{
    QStringDecoder decoder(QStringDecoder::Utf16BE, QStringConverter::Flag::Stateless);
    const QString text = decoder.decode(name);
    return text;
}

// True for files whose sectors have more than the usual data. Discs with the XA extension mark them.
bool IsWholeFile(const QByteArray& systemUse)
{
    constexpr qsizetype MARK_START = 6;
    constexpr qsizetype FLAGS_START = 4;
    constexpr quint8 HAS_LONG_SECTORS = 0x10;
    constexpr quint8 IS_INTERLEAVED = 0x20;
    constexpr quint8 IS_SOUND_TRACK = 0x40;
    const bool isMarked = systemUse.size() >= MARK_START + 2 && systemUse.sliced(MARK_START, 2) == "XA";
    return isMarked && (static_cast<quint8>(systemUse.at(FLAGS_START)) & (HAS_LONG_SECTORS | IS_INTERLEAVED | IS_SOUND_TRACK)) != 0;
}

// A file that mkzftree packed: a header, a table with the place of each block, and the blocks
NSourcePtr OpenZisofs(const NFileReaderPtr& file, quint64 size)
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint8 MIN_BLOCK_BITS = 15;
    constexpr quint8 MAX_BLOCK_BITS = 20;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    if(header.ReadBytes(8) != QByteArrayLiteral("\x37\xE4\x53\x96\xC9\xDB\xD6\x07"))
    {
        ThrowUnsupported(QStringLiteral("zisofs"));
    }
    const quint32 storedSize = header.ReadLe32();
    const quint64 tableOffset = header.ReadU8() * sizeof(quint32);
    const quint8 blockBits = header.ReadU8();
    if(storedSize != size || blockBits < MIN_BLOCK_BITS || blockBits > MAX_BLOCK_BITS)
    {
        ThrowDamaged();
    }
    const quint64 blockSize = 1ULL << blockBits;
    const quint64 blockCount = (size + blockSize - 1) / blockSize;
    const QByteArray table = file->ReadBlock(tableOffset, (blockCount + 1) * sizeof(quint32));
    return std::make_unique<NBlockSource>(blockCount, blockSize, [file, table, size, blockSize](quint64 index)
                                          {
                                              constexpr quint64 ZLIB_HEADER_SIZE = 2;
                                              NBlockSource::NBlock block(static_cast<size_t>(std::min(blockSize, size - index * blockSize)));
                                              NByteParser places(table);
                                              places.Seek(index * sizeof(quint32));
                                              const quint64 start = places.ReadLe32();
                                              const quint64 end = places.ReadLe32();
                                              if(end < start || end - start > 2 * blockSize)
                                              {
                                                  ThrowDamaged();
                                              }
                                              // A block without data is zero.
                                              if(end > start)
                                              {
                                                  const QByteArray packed = file->ReadBlock(start, end - start);
                                                  NInflateDecoder(MakeInput(std::make_unique<NMemorySource>(packed.mid(ZLIB_HEADER_SIZE)))).ReadExact(block.data(), block.size());
                                              }
                                              return block;
                                          });
}

}

NIsoParser::NIsoParser(NFileReaderPtr file, NFileReaderPtr wholeSectors)
    : file(std::move(file))
    , wholeSectors(std::move(wholeSectors))
{
}

bool NIsoParser::IsMatch(const NFileReader& file)
{
    const QByteArray start = file.Peek(FIRST_DESCRIPTOR * SECTOR_SIZE, 8);
    return start.size() == 8 && start.mid(1, 5) == "CD001";
}

NArchiveReaderPtr NIsoParser::Parse()
{
    this->reader = std::make_unique<NPackedReader>();
    ReadDescriptors();
    DetectRockRidge();
    // Rock Ridge has permissions and links, so it is better than Joliet.
    this->isJoliet = this->hasJoliet && !this->hasRockRidge;
    ReadDirectory(this->isJoliet ? this->jolietRoot : this->root, QString(), 0);
    return std::move(this->reader);
}

void NIsoParser::ReadDescriptors()
{
    bool hasPrimary = false;
    for(quint64 index = 0; index < MAX_DESCRIPTORS; index++)
    {
        const QByteArray sector = this->file->Peek((FIRST_DESCRIPTOR + index) * SECTOR_SIZE, SECTOR_SIZE);
        if(sector.size() < static_cast<qsizetype>(SECTOR_SIZE) || sector.mid(1, 5) != "CD001")
        {
            break;
        }
        const quint8 kind = static_cast<quint8>(sector.at(0));
        if(kind == DESCRIPTOR_END)
        {
            break;
        }
        NByteParser parser(sector);
        parser.Seek(ROOT_POS);
        const QByteArray escape = sector.mid(ESCAPE_POS, 3);
        if(kind == DESCRIPTOR_PRIMARY && !hasPrimary)
        {
            const std::optional<NRecord> record = ReadRecord(parser);
            parser.Seek(BLOCK_SIZE_POS);
            this->blockSize = parser.ReadLe16();
            if(!record || this->blockSize < 512 || this->blockSize > SECTOR_SIZE || !std::has_single_bit(this->blockSize))
            {
                ThrowDamaged();
            }
            this->root = *record;
            hasPrimary = true;
        }
        else if(kind == DESCRIPTOR_SUPPLEMENTARY && (escape == "%/@" || escape == "%/C" || escape == "%/E"))
        {
            const std::optional<NRecord> record = ReadRecord(parser);
            this->hasJoliet = record.has_value();
            this->jolietRoot = record.value_or(NRecord{});
        }
    }
    if(!hasPrimary)
    {
        ThrowDamaged();
    }
}

std::optional<NIsoParser::NRecord> NIsoParser::ReadRecord(NByteParser& parser)
{
    const quint64 start = parser.GetPos();
    const quint8 size = parser.ReadU8();
    if(size == 0)
    {
        return std::nullopt;
    }
    if(size <= RECORD_HEADER_SIZE)
    {
        ThrowDamaged();
    }
    NRecord record;
    const quint8 attributeBlocks = parser.ReadU8();
    record.block = parser.ReadLe32();
    record.block += attributeBlocks;
    parser.Skip(sizeof(quint32));
    record.size = parser.ReadLe32();
    parser.Skip(sizeof(quint32));
    record.modified = ReadTime(parser);
    record.flags = parser.ReadU8();
    parser.Skip(6);
    const quint8 nameSize = parser.ReadU8();
    const quint64 namePadding = nameSize % 2 == 0 ? 1 : 0;
    if(RECORD_HEADER_SIZE + nameSize > size)
    {
        ThrowDamaged();
    }
    record.name = parser.ReadBytes(nameSize);
    const quint64 used = RECORD_HEADER_SIZE + nameSize + namePadding;
    if(used < size)
    {
        parser.Skip(namePadding);
        record.systemUse = parser.ReadBytes(size - used);
    }
    parser.Seek(start + size);
    return record;
}

void NIsoParser::DetectRockRidge()
{
    // The first record of the root directory starts with an "SP" field.
    const QByteArray sector = this->file->Peek(this->root.block * this->blockSize, SECTOR_SIZE);
    if(sector.size() < static_cast<qsizetype>(SECTOR_SIZE))
    {
        ThrowDamaged();
    }
    NByteParser parser(sector);
    const std::optional<NRecord> first = ReadRecord(parser);
    if(first)
    {
        const qsizetype pos = first->systemUse.indexOf(QByteArrayView("SP\x07\x01\xBE\xEF", 6));
        this->hasRockRidge = pos >= 0 && pos + 7 <= first->systemUse.size();
        this->skippedBytes = this->hasRockRidge ? static_cast<quint8>(first->systemUse.at(pos + 6)) : 0;
    }
}

quint64 NIsoParser::GetDirectorySize(quint64 block) const
{
    NByteParser parser(this->file->ReadBlock(block * this->blockSize, SECTOR_SIZE));
    const std::optional<NRecord> self = ReadRecord(parser);
    if(!self)
    {
        ThrowDamaged();
    }
    return self->size;
}

void NIsoParser::ReadDirectory(const NRecord& directory, const QString& path, int depth)
{
    if(directory.size > MAX_DIRECTORY_SIZE || depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const qsizetype oldCount = this->visited.size();
    this->visited.insert(directory.block);
    if(this->visited.size() == oldCount)
    {
        return; // a loop, or a second way to the same directory
    }

    NByteParser parser(this->file->ReadBlock(directory.block * this->blockSize, directory.size));
    std::vector<NExtent> extents; // of a file that has several records
    quint64 totalSize = 0;
    while(parser.GetLeft() > 0)
    {
        const std::optional<NRecord> record = ReadRecord(parser);
        if(!record)
        {
            // Records do not cross sectors. The rest of the sector is empty.
            const quint64 next = (parser.GetPos() + SECTOR_SIZE - 1) / SECTOR_SIZE * SECTOR_SIZE;
            parser.Seek(std::min(next, parser.GetPos() + parser.GetLeft()));
            continue;
        }
        const bool isSelfOrParent = record->name.size() == 1 && (record->name.at(0) == '\0' || record->name.at(0) == '\1');
        if(isSelfOrParent || (record->flags & FLAG_ASSOCIATED) != 0)
        {
            continue;
        }
        extents.push_back({ record->block * this->blockSize, record->size });
        totalSize += record->size;
        if((record->flags & FLAG_MORE_EXTENTS) == 0)
        {
            AddRecord(*record, extents, totalSize, path, depth);
            extents.clear();
            totalSize = 0;
        }
    }
}

void NIsoParser::AddRecord(const NRecord& record, std::vector<NExtent>& extents, quint64 totalSize, const QString& parentPath, int depth)
{
    const NRockRidge rock = this->hasRockRidge ? ReadRockRidge(record) : NRockRidge{};
    if(rock.isMoved)
    {
        return; // the entry at the original place points here
    }
    NArchiveEntry entry;
    entry.path = parentPath + (rock.name.isEmpty() ? GetName(record) : NNameDecoder::Decode(rock.name));
    entry.modified = rock.modified.isValid() ? rock.modified : record.modified;
    entry.isDirectory = (record.flags & FLAG_DIRECTORY) != 0 || rock.childBlock;
    if(entry.isDirectory)
    {
        NRecord directory = record;
        if(rock.childBlock)
        {
            directory.block = *rock.childBlock;
            directory.size = GetDirectorySize(directory.block);
        }
        const QString path = entry.path + QLatin1Char('/');
        this->reader->AddEntry(std::move(entry));
        ReadDirectory(directory, path, depth + 1);
        return;
    }

    if(!rock.linkTarget.isEmpty())
    {
        entry.linkTarget = NNameDecoder::Decode(rock.linkTarget);
        this->reader->AddEntry(std::move(entry));
        return;
    }
    const NUnixMode mode(rock.mode.value_or(0));
    if(!mode.IsFile())
    {
        return; // devices and pipes
    }
    if(this->wholeSectors && IsWholeFile(record.systemUse))
    {
        constexpr quint64 WHOLE_SIZE = 2352;
        const quint64 wholeSize = (totalSize + SECTOR_SIZE - 1) / SECTOR_SIZE * WHOLE_SIZE;
        const quint64 start = extents.front().offset / SECTOR_SIZE * WHOLE_SIZE;
        entry.size = static_cast<qint64>(wholeSize);
        this->reader->AddFile(std::move(entry), wholeSize, std::nullopt, [file = this->wholeSectors, start, wholeSize]
                              {
                                  NSourcePtr source = std::make_unique<NFileSource>(file, start, wholeSize);
                                  return source;
                              });
        return;
    }
    const quint64 size = rock.realSize.value_or(totalSize);
    entry.size = static_cast<qint64>(size);
    entry.isExecutable = mode.IsExecutable();
    this->reader->AddFile(std::move(entry), size, std::nullopt, [file = this->file, pieces = std::move(extents), size, isPacked = rock.realSize.has_value()]
                          {
                              NSourcePtr source = isPacked ? OpenZisofs(std::make_shared<NFileReader>(file, pieces), size) : std::make_unique<NFileSource>(file, pieces);
                              return source;
                          });
}

QString NIsoParser::GetName(const NRecord& record) const
{
    QString name = this->isJoliet ? DecodeUtf16Be(record.name) : NNameDecoder::Decode(record.name);
    const qsizetype version = name.lastIndexOf(QLatin1Char(';'));
    if(version > 0)
    {
        name.truncate(version);
    }
    if(!this->isJoliet && name.size() > 1 && name.endsWith(QLatin1Char('.')))
    {
        name.chop(1); // the dot is there even without an extension
    }
    return name;
}

NIsoParser::NRockRidge NIsoParser::ReadRockRidge(const NRecord& record) const
{
    constexpr int MAX_CONTINUATIONS = 64;
    NRockRidge result;
    std::optional<NExtent> next;
    bool isLinkOpen = false;
    ReadSystemUse(record.systemUse.mid(static_cast<qsizetype>(this->skippedBytes)), result, next, isLinkOpen);
    for(int count = 0; next && count < MAX_CONTINUATIONS; count++)
    {
        const NExtent area = *next;
        next.reset();
        if(area.size > SECTOR_SIZE)
        {
            ThrowDamaged();
        }
        ReadSystemUse(this->file->ReadBlock(area.offset, area.size), result, next, isLinkOpen);
    }
    return result;
}

void NIsoParser::ReadSystemUse(const QByteArray& area, NRockRidge& result, std::optional<NExtent>& next, bool& isLinkOpen) const
{
    constexpr quint8 FIELD_HEADER_SIZE = 4;
    NByteParser parser(area);
    while(parser.GetLeft() >= FIELD_HEADER_SIZE)
    {
        const QByteArray id = parser.ReadBytes(2);
        const quint8 size = parser.ReadU8();
        parser.Skip(1);
        if(size < FIELD_HEADER_SIZE || size - FIELD_HEADER_SIZE > static_cast<qint64>(parser.GetLeft()) || id == "ST")
        {
            break;
        }
        const QByteArray data = parser.ReadBytes(size - FIELD_HEADER_SIZE);
        NByteParser field(data);
        if(id == "CE" && data.size() >= 24)
        {
            NExtent area;
            area.offset = quint64{ field.ReadLe32() } * this->blockSize;
            field.Skip(sizeof(quint32));
            area.offset += field.ReadLe32();
            field.Skip(sizeof(quint32));
            area.size = field.ReadLe32();
            next = area;
        }
        else if(id == "NM" && data.size() > 1)
        {
            constexpr quint8 FLAG_CURRENT_OR_PARENT = 0x06;
            if((field.ReadU8() & FLAG_CURRENT_OR_PARENT) == 0)
            {
                result.name += data.sliced(1);
            }
        }
        else if(id == "PX" && data.size() >= 8)
        {
            result.mode = field.ReadLe32();
        }
        else if(id == "SL" && !data.isEmpty())
        {
            // The target is a list of components. A flag tells if a component continues in the next one.
            field.Skip(1);
            while(field.GetLeft() >= 2)
            {
                const quint8 flags = field.ReadU8();
                const quint8 partSize = field.ReadU8();
                if(partSize > field.GetLeft())
                {
                    break;
                }
                const QByteArray part = field.ReadBytes(partSize);
                if(!result.linkTarget.isEmpty() && !isLinkOpen && !result.linkTarget.endsWith('/'))
                {
                    result.linkTarget += '/';
                }
                if((flags & 0x02) != 0)
                {
                    result.linkTarget += '.';
                }
                else if((flags & 0x04) != 0)
                {
                    result.linkTarget += "..";
                }
                else if((flags & 0x08) != 0)
                {
                    result.linkTarget = "/";
                }
                else
                {
                    result.linkTarget += part;
                }
                isLinkOpen = (flags & 0x01) != 0;
            }
        }
        else if(id == "TF" && !data.isEmpty())
        {
            constexpr quint8 FLAG_CREATED = 0x01;
            constexpr quint8 FLAG_MODIFIED = 0x02;
            constexpr quint8 FLAG_LONG_FORM = 0x80;
            const quint8 flags = field.ReadU8();
            const bool isShort = (flags & FLAG_LONG_FORM) == 0;
            if((flags & FLAG_MODIFIED) != 0 && isShort && field.GetLeft() >= ((flags & FLAG_CREATED) != 0 ? 14U : 7U))
            {
                field.Skip((flags & FLAG_CREATED) != 0 ? 7 : 0);
                result.modified = ReadTime(field);
            }
        }
        else if(id == "CL" && data.size() >= 8)
        {
            result.childBlock = field.ReadLe32();
        }
        else if(id == "RE")
        {
            result.isMoved = true;
        }
        else if(id == "ZF" && data.size() >= 8)
        {
            constexpr quint64 SIZE_POS = 4;
            field.Seek(SIZE_POS);
            result.realSize = field.ReadLe32();
        }
    }
}

}
