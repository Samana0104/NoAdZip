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

constexpr quint64 ANCHOR_SECTOR = 256;
constexpr quint64 MAX_VOLUME_DESCRIPTORS = 256;
constexpr int MAX_DEPTH = 256;
constexpr quint64 MAX_DIRECTORY_SIZE = 256ULL * 1024 * 1024;
constexpr size_t MAX_PIECES = 1024 * 1024;

constexpr quint8 KIND_DIRECTORY = 4;
constexpr quint8 KIND_FILE = 5;
constexpr quint8 KIND_LINK = 12;
constexpr quint8 KIND_REAL_TIME_FILE = 249;

constexpr quint32 SIZE_MASK = 0x3FFFFFFF; // the two highest bits of an extent size tell its type

// Gives the pieces of a file one after another.
class NUdfSource final : public NByteSource
{
public:
    NUdfSource(NFileReaderPtr file, std::vector<NExtent> extents, std::vector<bool> isZero)
        : file(std::move(file))
        , extents(std::move(extents))
        , isZero(std::move(isZero))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        while(this->index < this->extents.size() && this->extents[this->index].size == 0)
        {
            this->index++;
        }
        size_t count = 0;
        if(this->index < this->extents.size())
        {
            NExtent& extent = this->extents[this->index];
            count = static_cast<size_t>(std::min<quint64>(size, extent.size));
            if(this->isZero[this->index])
            {
                std::memset(out, 0, count);
            }
            else
            {
                count = this->file->ReadAt(extent.offset, out, count);
            }
            extent.offset += count;
            extent.size -= count;
        }
        return count;
    }

private:
    NFileReaderPtr file;
    std::vector<NExtent> extents;
    std::vector<bool> isZero;
    size_t index = 0;
};

}

NUdfParser::NUdfParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

bool NUdfParser::IsMatch(const NFileReader& file)
{
    // The list of descriptors after the first 16 sectors names the file system.
    constexpr quint64 FIRST_SECTOR = 16;
    constexpr quint64 MAX_SECTORS = 32;
    const QByteArray area = file.Peek(FIRST_SECTOR * SECTOR_SIZE, MAX_SECTORS * SECTOR_SIZE);
    bool hasName = false;
    for(qsizetype pos = 0; pos + 6 <= area.size(); pos += static_cast<qsizetype>(SECTOR_SIZE))
    {
        const QByteArray name = area.mid(pos + 1, 5);
        hasName = hasName || name == "NSR02" || name == "NSR03";
    }
    const QByteArray anchor = file.Peek(ANCHOR_SECTOR * SECTOR_SIZE, sizeof(quint16));
    return hasName && anchor.size() == 2 && qFromLittleEndian<quint16>(anchor.constData()) == TAG_ANCHOR;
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
    QByteArray block = this->file->ReadBlock(offset, SECTOR_SIZE);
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
    const QByteArray anchor = ReadDescriptor(ANCHOR_SECTOR * SECTOR_SIZE, TAG_ANCHOR);
    if(anchor.isEmpty())
    {
        ThrowDamaged();
    }
    NByteParser parser(anchor);
    parser.Seek(16);
    const quint64 count = std::min<quint64>(parser.ReadLe32() / SECTOR_SIZE, MAX_VOLUME_DESCRIPTORS);
    const quint64 first = parser.ReadLe32();
    QByteArray volume;
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 offset = (first + index) * SECTOR_SIZE;
        const QByteArray partition = ReadDescriptor(offset, TAG_PARTITION);
        if(!partition.isEmpty())
        {
            NByteParser fields(partition);
            NPartition entry;
            fields.Seek(22);
            entry.number = fields.ReadLe16();
            fields.Seek(188);
            entry.start = quint64{ fields.ReadLe32() } * SECTOR_SIZE;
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
    const QByteArray fileSet = ReadDescriptor(GetOffset(ReadAddress(fields)), TAG_FILE_SET);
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
    if(parser.ReadLe32() != SECTOR_SIZE)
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
        const bool isMetadata = kind != MAP_PHYSICAL && data.contains("*UDF Metadata Partition");
        if(kind != MAP_PHYSICAL && !isMetadata)
        {
            ThrowUnsupported(QStringLiteral("UDF")); // discs that were written in several steps
        }
        map.Seek(isMetadata ? 36 : 2);
        const quint16 number = map.ReadLe16();
        const auto partition = std::ranges::find(this->physical, number, &NPartition::number);
        if(partition == this->physical.end())
        {
            ThrowDamaged();
        }
        this->partitions.push_back(*partition);
        if(isMetadata)
        {
            // The blocks of this partition are the content of a file in the physical one.
            NNode node;
            const quint32 block = map.ReadLe32();
            const auto base = std::ranges::find(this->partitions, number, &NPartition::number);
            node = ReadNode({ block, static_cast<quint16>(base - this->partitions.begin()) });
            NPartition& entry = this->partitions.back();
            entry.isMetadata = true;
            for(const NPiece& piece : node.pieces)
            {
                entry.extents.push_back({ piece.offset.value_or(0), piece.size });
            }
        }
    }
}

quint64 NUdfParser::GetOffset(const NAddress& address) const
{
    if(address.partition >= this->partitions.size())
    {
        ThrowDamaged();
    }
    const NPartition& partition = this->partitions[address.partition];
    quint64 position = quint64{ address.block } * SECTOR_SIZE;
    if(!partition.isMetadata)
    {
        return partition.start + position;
    }
    for(const NExtent& extent : partition.extents)
    {
        if(position < extent.size)
        {
            return extent.offset + position;
        }
        position -= extent.size;
    }
    ThrowDamaged();
}

NUdfParser::NNode NUdfParser::ReadNode(const NAddress& address) const
{
    constexpr quint16 LAYOUT_MASK = 7;
    constexpr quint16 LAYOUT_LONG = 1;
    constexpr quint16 LAYOUT_INLINE = 3;
    constexpr quint32 ANY_EXECUTE = 0x1 | 0x20 | 0x400;

    const quint64 offset = GetOffset(address);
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
        ReadPieces(area, layout == LAYOUT_LONG, address.partition, node);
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
            if(node.pieces.size() >= MAX_PIECES)
            {
                ThrowDamaged();
            }
            NPiece piece;
            piece.size = std::min(size, left);
            if(type == TYPE_RECORDED)
            {
                piece.offset = GetOffset(address);
            }
            left -= piece.size;
            node.pieces.push_back(piece);
        }
        if(!next)
        {
            break;
        }
        // A block with more pieces: a tag, the offset of the previous one, and the size of the list
        NByteParser block(this->file->ReadBlock(GetOffset(*next), SECTOR_SIZE));
        block.Seek(20);
        area = block.ReadBytes(std::min<quint64>(block.ReadLe32(), SECTOR_SIZE - 24));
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
    for(const NPiece& piece : node.pieces)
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
        std::vector<NExtent> extents;
        std::vector<bool> isZero;
        for(const NPiece& piece : node.pieces)
        {
            extents.push_back({ piece.offset.value_or(0), piece.size });
            isZero.push_back(!piece.offset);
        }
        entry.size = static_cast<qint64>(node.size);
        entry.isExecutable = node.isExecutable;
        this->reader->AddFile(std::move(entry), node.size, std::nullopt, [file = this->file, extents = std::move(extents), isZero = std::move(isZero)]
                              {
                                  NSourcePtr source = std::make_unique<NUdfSource>(file, extents, isZero);
                                  return source;
                              });
    }
}

}
