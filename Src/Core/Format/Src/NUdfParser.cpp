#include "NUdfParser.h"

#include <QTimeZone>
#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr quint16 TAG_ANCHOR = 2;
constexpr quint16 TAG_PARTITION = 5;
constexpr quint16 TAG_LOGICAL_VOLUME = 6;
constexpr quint16 TAG_END = 8;
constexpr quint16 TAG_FILE_SET = 256;
constexpr quint16 TAG_NAME = 257;
constexpr quint16 TAG_FILE = 261;
constexpr quint16 TAG_LARGE_FILE = 266;

constexpr quint64 ANCHOR_SECTOR = 256; // also counted from the end
constexpr std::array<quint64, 4> SECTOR_SIZES{ 2048, 512, 4096, 1024 };
constexpr quint64 MAX_VOLUME_DESCRIPTORS = 256;
constexpr int MAX_DEPTH = 256;
constexpr quint64 MAX_DIRECTORY_SIZE = 256ULL * 1024 * 1024;
constexpr size_t MAX_PIECES = 1024 * 1024;
constexpr size_t MAX_TABLE_SIZE = 1024 * 1024;

constexpr quint8 KIND_DIRECTORY = 4;
constexpr quint8 KIND_FILE = 5;
constexpr quint8 KIND_LINK = 12;
constexpr quint8 KIND_REAL_TIME_FILE = 249;

constexpr quint32 SIZE_MASK = 0x3FFFFFFF; // the two highest bits of an extent size tell its type

}

NUdfParser::NUdfParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

bool NUdfParser::IsMatch(const NFileReader& file)
{
    // The list of descriptors after the first 32 KiB names the file system.
    constexpr quint64 LIST_OFFSET = 32768;
    constexpr quint64 ITEM_SIZE = 2048;
    constexpr quint64 MAX_ITEMS = 32;
    const QByteArray area = file.Peek(LIST_OFFSET, MAX_ITEMS * ITEM_SIZE);
    bool hasName = false;
    for(qsizetype pos = 0; pos + 6 <= area.size(); pos += static_cast<qsizetype>(ITEM_SIZE))
    {
        const QByteArray name = area.mid(pos + 1, 5);
        hasName = hasName || name == "NSR02" || name == "NSR03";
    }
    const bool isMatch = hasName && FindAnchor(file).has_value();
    return isMatch;
}

std::optional<NUdfParser::NAnchor> NUdfParser::FindAnchor(const NFileReader& file)
{
    constexpr qsizetype LOCATION_POS = 12;
    std::optional<NAnchor> anchor;
    for(const quint64 size : SECTOR_SIZES)
    {
        const quint64 count = file.GetSize() / size;
        for(const quint64 sector : { ANCHOR_SECTOR, count - 1, count - 1 - ANCHOR_SECTOR })
        {
            if(!anchor && sector < count)
            {
                constexpr qsizetype TAG_SIZE = LOCATION_POS + sizeof(quint32);
                const QByteArray tag = file.Peek(sector * size, TAG_SIZE);
                if(tag.size() == TAG_SIZE && qFromLittleEndian<quint16>(tag.constData()) == TAG_ANCHOR && qFromLittleEndian<quint32>(tag.constData() + LOCATION_POS) == sector)
                {
                    anchor = { size, sector };
                }
            }
        }
    }
    return anchor;
}

NArchiveReaderPtr NUdfParser::Parse()
{
    this->reader = std::make_unique<NPackedReader>();
    ReadVolume();
    const NNode node = ReadNode(this->root);
    if(node.kind != KIND_DIRECTORY)
    {
        ThrowDamaged();
    }
    ReadDirectory(this->root, node, QString(), 0);
    return std::move(this->reader);
}

QByteArray NUdfParser::ReadDescriptor(quint64 offset, quint16 kind) const
{
    constexpr qsizetype TAG_SIZE = 16;
    constexpr qsizetype CHECKSUM_POS = 4;
    QByteArray block = this->file->ReadBlock(offset, this->sectorSize);
    quint8 sum = 0;
    for(qsizetype index = 0; index < TAG_SIZE; index++)
    {
        sum = static_cast<quint8>(sum + (index == CHECKSUM_POS ? 0 : static_cast<quint8>(block.at(index))));
    }
    if(sum != static_cast<quint8>(block.at(CHECKSUM_POS)) || qFromLittleEndian<quint16>(block.constData()) != kind)
    {
        block.clear();
    }
    return block;
}

NUdfParser::NAddress NUdfParser::ReadAddress(NByteParser& parser)
{
    NAddress address;
    address.block = parser.ReadLe32();
    address.partition = parser.ReadLe16();
    return address;
}

QDateTime NUdfParser::ReadTime(NByteParser& parser)
{
    constexpr int NO_ZONE = -2047;
    const quint16 zoneField = parser.ReadLe16();
    const QDate date(static_cast<qint16>(parser.ReadLe16()), 1, 1);
    const int month = parser.ReadU8();
    const int day = parser.ReadU8();
    const int hour = parser.ReadU8();
    const int minute = parser.ReadU8();
    const int second = parser.ReadU8();
    parser.Skip(3);
    // The lowest 12 bits are the time zone in minutes, with a sign.
    const int zone = static_cast<qint16>(static_cast<quint16>(zoneField << 4)) >> 4;
    const QDate fullDate(date.year(), month, day);
    const QTime time(hour, minute, second);
    QDateTime result;
    if(fullDate.isValid() && time.isValid())
    {
        constexpr int MAX_ZONE = 14 * 60;
        result = zone == NO_ZONE ? QDateTime(fullDate, time) : QDateTime(fullDate, time, QTimeZone::fromSecondsAheadOfUtc(qBound(-MAX_ZONE, zone, MAX_ZONE) * 60)).toLocalTime();
    }
    return result;
}

QString NUdfParser::ReadName(const QByteArray& data)
{
    constexpr char WIDE_LETTERS = 16;
    QString name;
    if(data.isEmpty())
    {
        return name;
    }
    if(data.at(0) == WIDE_LETTERS)
    {
        const qsizetype size = (data.size() - 1) / 2;
        name.resize(size);
        qFromBigEndian<char16_t>(data.constData() + 1, size, name.data());
    }
    else
    {
        name = QString::fromLatin1(data.sliced(1));
    }
    return name;
}

void NUdfParser::ReadVolume()
{
    const std::optional<NAnchor> place = FindAnchor(*this->file);
    if(!place)
    {
        ThrowDamaged();
    }
    this->sectorSize = place->sectorSize;
    const QByteArray anchor = ReadDescriptor(place->sector * this->sectorSize, TAG_ANCHOR);
    if(anchor.isEmpty())
    {
        ThrowDamaged();
    }
    NByteParser parser(anchor);
    parser.Seek(16);
    const quint64 count = std::min<quint64>(parser.ReadLe32() / this->sectorSize, MAX_VOLUME_DESCRIPTORS);
    const quint64 first = parser.ReadLe32();
    QByteArray volume;
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 offset = (first + index) * this->sectorSize;
        const QByteArray partition = ReadDescriptor(offset, TAG_PARTITION);
        if(!partition.isEmpty())
        {
            NByteParser fields(partition);
            NPartition entry;
            fields.Seek(22);
            entry.number = fields.ReadLe16();
            fields.Seek(188);
            entry.start = quint64{ fields.ReadLe32() } * this->sectorSize;
            this->physical.push_back(entry);
        }
        const QByteArray logical = ReadDescriptor(offset, TAG_LOGICAL_VOLUME);
        volume = logical.isEmpty() ? volume : logical;
        if(!ReadDescriptor(offset, TAG_END).isEmpty())
        {
            break;
        }
    }
    if(volume.isEmpty())
    {
        ThrowDamaged();
    }
    ReadPartitionMaps(volume);

    NByteParser fields(volume);
    fields.Seek(248 + sizeof(quint32));
    const QByteArray fileSet = ReadDescriptor(GetPlace(ReadAddress(fields)).offset, TAG_FILE_SET);
    if(fileSet.isEmpty())
    {
        ThrowDamaged();
    }
    NByteParser setFields(fileSet);
    setFields.Seek(400 + sizeof(quint32));
    this->root = ReadAddress(setFields);
}

void NUdfParser::ReadPartitionMaps(const QByteArray& descriptor)
{
    constexpr quint8 MAP_PHYSICAL = 1;
    NByteParser parser(descriptor);
    parser.Seek(212);
    if(parser.ReadLe32() != this->sectorSize)
    {
        ThrowUnsupported(QStringLiteral("UDF"));
    }
    parser.Seek(268);
    const quint32 count = parser.ReadLe32();
    parser.Seek(440);
    for(quint32 index = 0; index < count; index++)
    {
        const quint8 kind = parser.ReadU8();
        const quint8 size = parser.ReadU8();
        if(size < 6)
        {
            ThrowDamaged();
        }
        const QByteArray data = parser.ReadBytes(size - 2U);
        NByteParser map(data);
        const auto isKind = [&](const char* name)
        {
            const bool isMatch = kind != MAP_PHYSICAL && data.contains(name);
            return isMatch;
        };
        map.Seek(kind == MAP_PHYSICAL ? 2 : 36);
        const quint16 number = map.ReadLe16();
        const auto physicalPartition = std::ranges::find(this->physical, number, &NPartition::number);
        if(physicalPartition == this->physical.end())
        {
            ThrowDamaged();
        }
        NPartition partition = *physicalPartition;
        if(isKind("*UDF Metadata Partition"))
        {
            // The blocks of this partition are the content of a file in the physical one.
            const NNode node = ReadNode(partition.start + quint64{ map.ReadLe32() } * this->sectorSize, FindBase(number));
            partition.isMapped = true;
            for(const NDataRun& piece : node.pieces)
            {
                partition.extents.push_back({ piece.offset.value_or(0), piece.size });
            }
        }
        else if(isKind("*UDF Sparable Partition"))
        {
            ReadSpareBlocks(map, partition);
        }
        else if(isKind("*UDF Virtual Partition"))
        {
            ReadVirtualBlocks(FindBase(number), partition);
        }
        else if(kind != MAP_PHYSICAL)
        {
            ThrowUnsupported(QStringLiteral("UDF"));
        }
        quint64 position = 0;
        for(const NExtent& extent : partition.extents)
        {
            partition.starts.push_back(position);
            position += extent.size;
        }
        if(partition.isMapped && partition.extents.empty())
        {
            ThrowDamaged();
        }
        this->partitions.push_back(std::move(partition));
    }
}

quint16 NUdfParser::FindBase(quint16 number) const
{
    const auto base = std::ranges::find(this->partitions, number, &NPartition::number);
    if(base == this->partitions.end())
    {
        ThrowDamaged();
    }
    return static_cast<quint16>(base - this->partitions.begin());
}

// Rewritable discs replace worn out packets with spare ones.
void NUdfParser::ReadSpareBlocks(NByteParser& map, NPartition& partition) const
{
    constexpr quint8 MAX_TABLES = 4;
    constexpr quint64 COUNT_POS = 48;
    constexpr quint64 ITEMS_POS = 56;
    constexpr quint32 FIRST_UNUSED = 0xFFFFFFF0;
    partition.packetSize = map.ReadLe16() * this->sectorSize;
    const quint8 tableCount = std::min(map.ReadU8(), MAX_TABLES);
    map.Skip(1);
    const quint32 tableSize = map.ReadLe32();
    if(partition.packetSize == 0 || tableSize < ITEMS_POS)
    {
        ThrowDamaged();
    }
    for(quint8 index = 0; index < tableCount && partition.packets.isEmpty(); index++)
    {
        const QByteArray table = this->file->Peek(map.ReadLe32() * this->sectorSize, std::min<size_t>(tableSize, MAX_TABLE_SIZE));
        if(!table.contains("*UDF Sparing Table"))
        {
            continue; // there are several copies
        }
        NByteParser parser(table);
        parser.Seek(COUNT_POS);
        const quint16 count = parser.ReadLe16();
        parser.Seek(ITEMS_POS);
        for(quint16 item = 0; item < count; item++)
        {
            const quint32 original = parser.ReadLe32();
            const quint32 replacement = parser.ReadLe32();
            if(original < FIRST_UNUSED)
            {
                partition.packets.insert(original * this->sectorSize / partition.packetSize, replacement * this->sectorSize);
            }
        }
    }
}

// Discs that can be written only once have a table that gives the newest place of each block. The last one written counts.
void NUdfParser::ReadVirtualBlocks(quint16 base, NPartition& partition) const
{
    constexpr quint64 MAX_SEARCH = 1024; // sectors
    constexpr quint8 KIND_TABLE = 248;
    constexpr quint8 KIND_OLD_TABLE = 0;
    constexpr qsizetype OLD_TRAILER_SIZE = 36;
    const quint64 count = this->file->GetSize() / this->sectorSize;
    for(quint64 back = 1; back <= std::min(count, MAX_SEARCH); back++)
    {
        const quint64 offset = (count - back) * this->sectorSize;
        if(ReadDescriptor(offset, TAG_FILE).isEmpty() && ReadDescriptor(offset, TAG_LARGE_FILE).isEmpty())
        {
            continue;
        }
        const NNode node = ReadNode(offset, base);
        QByteArray table = node.kind == KIND_TABLE || node.kind == KIND_OLD_TABLE ? ReadAll(node) : QByteArray();
        if(node.kind == KIND_OLD_TABLE)
        {
            table = table.last(std::min(table.size(), OLD_TRAILER_SIZE)).contains("*UDF Virtual Alloc Tbl") ? table.chopped(OLD_TRAILER_SIZE) : QByteArray();
        }
        else if(!table.isEmpty())
        {
            const quint16 headerSize = NByteParser(table).ReadLe16();
            table = table.mid(headerSize);
        }
        if(!table.isEmpty())
        {
            partition.isMapped = true;
            NByteParser parser(table);
            while(parser.GetLeft() >= sizeof(quint32))
            {
                partition.extents.push_back({ partition.start + parser.ReadLe32() * this->sectorSize, this->sectorSize });
            }
            return;
        }
    }
    ThrowDamaged();
}

// Where a block is, and how much data follows it there
NExtent NUdfParser::GetPlace(const NAddress& address) const
{
    if(address.partition >= this->partitions.size())
    {
        ThrowDamaged();
    }
    const NPartition& partition = this->partitions[address.partition];
    const quint64 position = address.block * this->sectorSize;
    NExtent place{ partition.start + position, std::numeric_limits<quint64>::max() };
    if(partition.isMapped)
    {
        const auto extent = std::ranges::upper_bound(partition.starts, position) - 1;
        const NExtent& found = partition.extents[static_cast<size_t>(extent - partition.starts.begin())];
        const quint64 inside = position - *extent;
        if(inside >= found.size)
        {
            ThrowDamaged();
        }
        place = { found.offset + inside, found.size - inside };
    }
    else if(partition.packetSize > 0)
    {
        const quint64 inside = position % partition.packetSize;
        const auto packet = partition.packets.constFind(position / partition.packetSize);
        place.offset = packet == partition.packets.cend() ? place.offset : *packet + inside;
        place.size = partition.packetSize - inside;
    }
    return place;
}

NUdfParser::NNode NUdfParser::ReadNode(const NAddress& address) const
{
    const NNode node = ReadNode(GetPlace(address).offset, address.partition);
    return node;
}

NUdfParser::NNode NUdfParser::ReadNode(quint64 offset, quint16 partition) const
{
    constexpr quint16 LAYOUT_MASK = 7;
    constexpr quint16 LAYOUT_LONG = 1;
    constexpr quint16 LAYOUT_INLINE = 3;
    constexpr quint32 ANY_EXECUTE = 0x1 | 0x20 | 0x400;

    QByteArray block = ReadDescriptor(offset, TAG_FILE);
    const bool isLarge = block.isEmpty();
    if(isLarge)
    {
        block = ReadDescriptor(offset, TAG_LARGE_FILE);
    }
    if(block.isEmpty())
    {
        ThrowDamaged();
    }
    NNode node;
    NByteParser parser(block);
    parser.Seek(27);
    node.kind = parser.ReadU8();
    parser.Seek(34);
    const quint16 layout = parser.ReadLe16() & LAYOUT_MASK;
    parser.Seek(44);
    node.isExecutable = (parser.ReadLe32() & ANY_EXECUTE) != 0;
    parser.Seek(56);
    node.size = parser.ReadLe64();
    parser.Seek(isLarge ? 92 : 84);
    node.modified = ReadTime(parser);
    parser.Seek(isLarge ? 208 : 168);
    const quint32 attributeSize = parser.ReadLe32();
    const quint32 areaSize = parser.ReadLe32();
    parser.Skip(attributeSize);
    const quint64 areaOffset = offset + parser.GetPos();
    const QByteArray area = parser.ReadBytes(areaSize);
    if(layout == LAYOUT_INLINE)
    {
        // Small files are stored in the node itself.
        if(node.size > areaSize)
        {
            ThrowDamaged();
        }
        node.pieces.push_back({ areaOffset, node.size });
    }
    else
    {
        ReadPieces(area, layout == LAYOUT_LONG, partition, node);
    }
    return node;
}

void NUdfParser::ReadPieces(const QByteArray& firstArea, bool isLong, quint16 partition, NNode& node) const
{
    constexpr quint32 TYPE_RECORDED = 0;
    constexpr quint32 TYPE_MORE_PIECES = 3;
    constexpr int MAX_AREAS = 100000;
    const quint64 itemSize = isLong ? 16 : 8;
    QByteArray area = firstArea;
    quint64 left = node.size;
    for(int count = 0; count < MAX_AREAS; count++)
    {
        NByteParser parser(area);
        std::optional<NAddress> next;
        while(parser.GetLeft() >= itemSize && !next)
        {
            const quint32 sizeField = parser.ReadLe32();
            NAddress address;
            address.block = parser.ReadLe32();
            address.partition = partition;
            if(isLong)
            {
                address.partition = parser.ReadLe16();
                parser.Skip(6);
            }
            const quint32 type = sizeField >> 30;
            const quint64 size = sizeField & SIZE_MASK;
            if(size == 0)
            {
                break;
            }
            if(type == TYPE_MORE_PIECES)
            {
                next = address;
                continue;
            }
            quint64 pieceLeft = std::min(size, left);
            left -= pieceLeft;
            while(pieceLeft > 0)
            {
                if(node.pieces.size() >= MAX_PIECES)
                {
                    ThrowDamaged();
                }
                NDataRun piece;
                piece.size = pieceLeft;
                if(type == TYPE_RECORDED)
                {
                    const NExtent place = GetPlace(address);
                    piece.offset = place.offset;
                    piece.size = std::min(piece.size, place.size);
                }
                pieceLeft -= piece.size;
                address.block += static_cast<quint32>(piece.size / this->sectorSize);
                node.pieces.push_back(piece);
            }
        }
        if(!next)
        {
            break;
        }
        // A block with more pieces: a tag, the offset of the previous one, and the size of the list
        NByteParser block(this->file->ReadBlock(GetPlace(*next).offset, this->sectorSize));
        block.Seek(20);
        area = block.ReadBytes(std::min<quint64>(block.ReadLe32(), this->sectorSize - 24));
    }
    if(left > 0)
    {
        ThrowDamaged();
    }
}

QByteArray NUdfParser::ReadAll(const NNode& node) const
{
    if(node.size > MAX_DIRECTORY_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray data;
    for(const NDataRun& piece : node.pieces)
    {
        data += piece.offset ? this->file->ReadBlock(*piece.offset, piece.size) : QByteArray(static_cast<qsizetype>(piece.size), '\0');
    }
    return data;
}

void NUdfParser::ReadDirectory(const NAddress& address, const NNode& node, const QString& path, int depth)
{
    constexpr quint64 HEADER_SIZE = 38;
    constexpr quint64 ALIGNMENT = 4;
    constexpr quint8 FLAG_DELETED = 0x04;
    constexpr quint8 FLAG_PARENT = 0x08;
    const quint64 key = (quint64{ address.partition } << 32) | address.block;
    const qsizetype oldCount = this->visited.size();
    this->visited.insert(key);
    if(this->visited.size() == oldCount || depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }

    NByteParser parser(ReadAll(node));
    while(parser.GetLeft() >= HEADER_SIZE)
    {
        const quint64 start = parser.GetPos();
        if(parser.ReadLe16() != TAG_NAME)
        {
            break;
        }
        parser.Seek(start + 18);
        const quint8 flags = parser.ReadU8();
        const quint8 nameSize = parser.ReadU8();
        parser.Skip(sizeof(quint32));
        const NAddress child = ReadAddress(parser);
        parser.Seek(start + 36);
        const quint16 extraSize = parser.ReadLe16();
        parser.Skip(extraSize);
        const QString name = ReadName(parser.ReadBytes(nameSize));
        const quint64 size = HEADER_SIZE + extraSize + nameSize;
        parser.Seek(std::min(start + (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT, parser.GetPos() + parser.GetLeft()));
        if((flags & (FLAG_DELETED | FLAG_PARENT)) == 0)
        {
            AddNode(child, path + name, depth);
        }
    }
}

void NUdfParser::AddNode(const NAddress& address, const QString& path, int depth)
{
    const NNode node = ReadNode(address);
    NArchiveEntry entry;
    entry.path = path;
    entry.modified = node.modified;
    if(node.kind == KIND_DIRECTORY)
    {
        entry.isDirectory = true;
        this->reader->AddEntry(std::move(entry));
        ReadDirectory(address, node, path + QLatin1Char('/'), depth + 1);
    }
    else if(node.kind == KIND_LINK)
    {
        // A list of components: kind, size of the name, version, name
        NByteParser parser(ReadAll(node));
        QStringList parts;
        while(parser.GetLeft() >= 4)
        {
            const quint8 kind = parser.ReadU8();
            const quint8 size = parser.ReadU8();
            parser.Skip(2);
            const QString name = ReadName(parser.ReadBytes(size));
            parts << (kind == 3 ? QStringLiteral("..") : (kind == 4 ? QStringLiteral(".") : name));
        }
        entry.linkTarget = parts.join(QLatin1Char('/'));
        this->reader->AddEntry(std::move(entry));
    }
    else if(node.kind == KIND_FILE || node.kind == KIND_REAL_TIME_FILE)
    {
        entry.size = static_cast<qint64>(node.size);
        entry.isExecutable = node.isExecutable;
        this->reader->AddFile(std::move(entry), node.size, std::nullopt, [file = this->file, pieces = node.pieces]
                              {
                                  NSourcePtr source = std::make_unique<NRunSource>(file, pieces);
                                  return source;
                              });
    }
}

}
