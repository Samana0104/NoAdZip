#include "NFirmwareParser.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NFirmwareCodec.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 16;
constexpr size_t MAX_PARTS = 500'000;
constexpr quint64 MAX_UNPACKED = 1024ULL * 1024 * 1024;

constexpr QByteArrayView VOLUME_MAGIC{ "_FVH", 4 };
constexpr qsizetype VOLUME_MAGIC_PLACE = 40;
constexpr qsizetype MIN_VOLUME_HEADER = 56;
constexpr qsizetype AREA_HEAD = 4096; // the descriptor of a chip
constexpr qsizetype FILE_ALIGNMENT = 8;
constexpr qsizetype SECTION_ALIGNMENT = 4;
constexpr quint32 EMPTY_IS_ONE = 0x800; // in the attributes of a volume

constexpr qsizetype CAPSULE_HEADER = 28;
constexpr QLatin1StringView UPDATE_CAPSULE("6DCBD5ED-E82D-4C44-BDA1-7194199AD92A");
constexpr std::array CAPSULES{
    UPDATE_CAPSULE,
    QLatin1StringView("3B6686BD-0D76-4030-B70E-B5519E2FC5A0"),
    QLatin1StringView("4A3CA68B-7723-48FB-803D-578CC1FEC44D"),
    QLatin1StringView("14EEBB90-890A-43DB-AED1-5D3C4588A418"),
    QLatin1StringView("539182B9-ABB5-4391-B69A-E3A943F72FCC"),
    QLatin1StringView("E20BAFD3-9914-4F4F-9537-3129E090EB3C"),
    QLatin1StringView("25B5FE76-8243-4A5C-A9BD-7EE3246198B5"),
};

[[nodiscard]] constexpr qsizetype AlignUp(qsizetype value, qsizetype unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] QString ToHex(quint64 number)
{
    constexpr int DIGITS = 8;
    constexpr int BASE = 16;
    const QString text = QStringLiteral("0x%1").arg(number, DIGITS, BASE, QLatin1Char('0'));
    return text;
}

// Text with two bytes for each letter, up to the first zero
[[nodiscard]] QString ReadText(const QByteArray& data)
{
    QString text;
    for(qsizetype place = 0; place + 2 <= data.size(); place += 2)
    {
        const char16_t letter = qFromLittleEndian<quint16>(data.constData() + place);
        if(letter == 0)
        {
            break;
        }
        text += QChar(letter);
    }
    return text;
}

[[nodiscard]] bool IsFileName(const QString& name)
{
    constexpr qsizetype MAX_NAME = 100;
    return !name.isEmpty() && name.size() <= MAX_NAME && !name.startsWith(QLatin1Char('.')) && std::ranges::none_of(name, [](QChar letter)
                                                                                                                    {
                                                                                                                        return !letter.isPrint() || QStringLiteral("/\\:*?\"<>|").contains(letter);
                                                                                                                    });
}

}

NFirmwareParser::NView NFirmwareParser::NView::Cut(qsizetype offset, qsizetype length) const
{
    if(offset < 0 || length < 0 || offset > this->size || length > this->size - offset)
    {
        ThrowDamaged();
    }
    return { this->data, this->start + offset, length };
}

NFirmwareParser::NView NFirmwareParser::NView::From(qsizetype offset) const
{
    const NView rest = Cut(offset, this->size - offset);
    return rest;
}

QByteArray NFirmwareParser::NView::ToBytes() const
{
    const QByteArray bytes = this->data.sliced(this->start, this->size);
    return bytes;
}

QByteArray NFirmwareParser::NView::Peek(qsizetype offset, qsizetype length) const
{
    const QByteArray bytes = offset < this->size ? this->data.sliced(this->start + offset, std::min(length, this->size - offset)) : QByteArray();
    return bytes;
}

bool NFirmwareParser::NView::IsEmpty() const
{
    const QByteArrayView bytes = QByteArrayView(this->data).sliced(this->start, this->size);
    return bytes.isEmpty() || ((bytes.front() == '\0' || bytes.front() == '\xFF') && std::ranges::all_of(bytes, [first = bytes.front()](char value)
                                                                                                         {
                                                                                                             return value == first;
                                                                                                         }));
}

NFirmwareParser::NFirmwareParser(NPackedReader& reader)
    : reader(reader)
{
}

void NFirmwareParser::Parse(const QByteArray& image)
{
    const NView all{ image, 0, image.size() };
    if(!ParseCapsule(all, QString()))
    {
        ParseImage(all, QString());
    }
}

QList<NFirmwareParser::NArea> NFirmwareParser::ReadAreas(const QByteArray& head, quint64 size)
{
    constexpr quint32 MAGIC = 0x0FF0A55A;
    constexpr qsizetype MIN_SIZE = AREA_HEAD;
    constexpr unsigned UNIT_SHIFT = 4;
    constexpr unsigned LIST_SHIFT = 16;
    constexpr unsigned AREA_SHIFT = 12;
    constexpr quint32 PLACE_MASK = 0x7FFF;
    constexpr std::array NAMES{ "Descriptor", "BIOS", "ME", "GbE", "Platform data", "Device expansion 1", "Second BIOS", "Microcode", "EC", "Device expansion 2", "IE", "10GbE 1", "10GbE 2", "", "", "PTT" };
    QList<NArea> areas;
    if(head.size() < MIN_SIZE)
    {
        return areas;
    }
    for(const qsizetype place : { 16, 0 })
    {
        if(qFromLittleEndian<quint32>(head.constData() + place) != MAGIC)
        {
            continue;
        }
        const quint32 map = qFromLittleEndian<quint32>(head.constData() + place + 4);
        const qsizetype list = static_cast<qsizetype>(((map >> LIST_SHIFT) & 0xFF) << UNIT_SHIFT);
        for(size_t index = 0; index < NAMES.size() && list + static_cast<qsizetype>((index + 1) * sizeof(quint32)) <= MIN_SIZE; index++)
        {
            const quint32 area = qFromLittleEndian<quint32>(head.constData() + list + static_cast<qsizetype>(index * sizeof(quint32)));
            const quint64 first = area & PLACE_MASK;
            const quint64 last = (area >> LIST_SHIFT) & PLACE_MASK;
            const quint64 start = first << AREA_SHIFT;
            if(last >= first && area != 0xFFFFFFFF && (area != 0 || index == 0) && start < size && *NAMES[index] != '\0')
            {
                areas.push_back({ QString::fromLatin1(NAMES[index]), start, std::min((last - first + 1) << AREA_SHIFT, size - start) });
            }
        }
        // The list itself is at the start, and no area lies over another one.
        std::ranges::stable_sort(areas, {}, &NArea::start);
        bool isRight = areas.size() > 1 && areas.front().start == 0;
        for(qsizetype index = 1; index < areas.size(); index++)
        {
            isRight = isRight && areas[index].start >= areas[index - 1].start + areas[index - 1].size;
        }
        if(isRight)
        {
            break;
        }
        areas.clear();
    }
    return areas;
}

bool NFirmwareParser::IsImage(const QByteArray& head, quint64 size)
{
    const QString guid = NFirmwareParts::ToText(head.left(NFirmwareParts::GUID_SIZE));
    const bool isCapsule = std::ranges::find(CAPSULES, guid) != CAPSULES.end() && head.size() >= CAPSULE_HEADER && qFromLittleEndian<quint32>(head.constData() + 16) < size;
    const bool isVolume = head.size() >= MIN_VOLUME_HEADER && QByteArrayView(head).sliced(VOLUME_MAGIC_PLACE, VOLUME_MAGIC.size()) == VOLUME_MAGIC && qFromLittleEndian<quint64>(head.constData() + 32) <= size;
    return isCapsule || isVolume || !ReadAreas(head, size).isEmpty();
}

std::optional<NFirmwareParser::NVolumeHead> NFirmwareParser::ReadVolumeHead(const NView& data)
{
    constexpr qsizetype MAX_HEADER = 4096;
    const QByteArray start = data.Peek(0, MAX_HEADER);
    if(start.size() < MIN_VOLUME_HEADER || QByteArrayView(start).sliced(VOLUME_MAGIC_PLACE, VOLUME_MAGIC.size()) != VOLUME_MAGIC)
    {
        return std::nullopt;
    }
    NByteParser parser(start);
    NVolumeHead head;
    head.start = parser.ReadBytes(NFirmwareParts::GUID_SIZE);
    if(head.start.count('\0') == head.start.size())
    {
        head.start.clear();
    }
    head.guid = NFirmwareParts::ToText(parser.ReadBytes(NFirmwareParts::GUID_SIZE));
    const quint64 size = parser.ReadLe64();
    parser.Skip(static_cast<quint64>(VOLUME_MAGIC.size()));
    head.attributes = parser.ReadLe32();
    const quint16 headerSize = parser.ReadLe16();
    parser.Skip(2);
    const quint16 extraPlace = parser.ReadLe16();
    parser.Skip(1);
    head.revision = parser.ReadU8();
    if(size > static_cast<quint64>(data.size) || headerSize < MIN_VOLUME_HEADER || headerSize > start.size() || headerSize % 2 != 0 || size < headerSize)
    {
        return std::nullopt;
    }
    quint16 sum = 0;
    for(qsizetype place = 0; place < headerSize; place += 2)
    {
        sum = static_cast<quint16>(sum + qFromLittleEndian<quint16>(start.constData() + place));
    }
    if(sum != 0 && !IS_FUZZING)
    {
        return std::nullopt;
    }
    head.size = static_cast<qsizetype>(size);
    head.headerSize = headerSize;
    if(headerSize >= MIN_VOLUME_HEADER + 8)
    {
        parser.Skip(4);
        head.blockSize = parser.ReadLe32();
    }
    constexpr qsizetype EXTRA_SIZE = NFirmwareParts::GUID_SIZE + 4;
    if(extraPlace != 0 && head.revision > 1 && extraPlace + EXTRA_SIZE <= head.size)
    {
        NByteParser extra(data.Cut(extraPlace, EXTRA_SIZE).ToBytes());
        head.name = NFirmwareParts::ToText(extra.ReadBytes(NFirmwareParts::GUID_SIZE));
        const quint32 extraSize = extra.ReadLe32();
        if(extraSize <= head.size - extraPlace)
        {
            constexpr qsizetype MAX_EXTRA = 4096;
            head.headerSize = extraPlace + static_cast<qsizetype>(extraSize);
            if(extraSize > EXTRA_SIZE && extraSize <= MAX_EXTRA)
            {
                head.extra = data.Cut(extraPlace + EXTRA_SIZE, static_cast<qsizetype>(extraSize) - EXTRA_SIZE).ToBytes();
            }
        }
    }
    head.headerSize = std::min(AlignUp(head.headerSize, FILE_ALIGNMENT), head.size);
    return head;
}

std::optional<qsizetype> NFirmwareParser::FindVolume(const QByteArray& data, qsizetype start)
{
    qsizetype found = data.indexOf(VOLUME_MAGIC, start + VOLUME_MAGIC_PLACE);
    while(found >= 0)
    {
        const qsizetype place = found - VOLUME_MAGIC_PLACE;
        if(place % FILE_ALIGNMENT == 0 && ReadVolumeHead({ data, place, data.size() - place }))
        {
            return place;
        }
        found = data.indexOf(VOLUME_MAGIC, found + 1);
    }
    return std::nullopt;
}

QString NFirmwareParser::MakeUnique(const QString& name, QSet<QString>& names)
{
    QString result = name;
    for(int number = 2; names.contains(result.toLower()); number++)
    {
        result = name + QLatin1Char(' ') + QString::number(number);
    }
    names.insert(result.toLower());
    return result;
}

void NFirmwareParser::AddFile(const QString& path, const NView& data)
{
    if(++this->partCount > MAX_PARTS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NArchiveEntry entry;
    entry.path = path;
    entry.size = data.size;
    this->reader.AddFile(std::move(entry), static_cast<quint64>(data.size), std::nullopt, [data]
                         {
                             NSourcePtr source = std::make_unique<NMemorySource>(data.ToBytes());
                             return source;
                         });
}

void NFirmwareParser::AddFile(const QString& path, const QByteArray& data)
{
    AddFile(path, NView{ data, 0, data.size() });
}

// An update for the firmware. What it holds can be an image again.
bool NFirmwareParser::ParseCapsule(const NView& image, const QString& folder)
{
    const QByteArray start = image.Peek(0, CAPSULE_HEADER);
    const QString guid = NFirmwareParts::ToText(start.left(NFirmwareParts::GUID_SIZE));
    if(start.size() < CAPSULE_HEADER || std::ranges::find(CAPSULES, guid) == CAPSULES.end())
    {
        return false;
    }
    const quint32 headerSize = qFromLittleEndian<quint32>(start.constData() + NFirmwareParts::GUID_SIZE);
    if(headerSize < CAPSULE_HEADER || headerSize >= image.size)
    {
        ThrowDamaged();
    }
    const NView body = image.From(headerSize);
    if(guid == UPDATE_CAPSULE)
    {
        ParseUpdates(body, folder);
    }
    else
    {
        ParseImage(body, folder);
    }
    return true;
}

// A list of drivers that are needed for the update, and of the data for several devices
void NFirmwareParser::ParseUpdates(const NView& image, const QString& folder)
{
    constexpr quint64 DEVICE_SIZE = 8;
    constexpr quint64 SUPPORT_SIZE = 8;
    NByteParser parser(image.ToBytes());
    parser.Skip(sizeof(quint32));
    const quint16 driverCount = parser.ReadLe16();
    const quint16 itemCount = parser.ReadLe16();
    std::vector<quint64> places;
    for(quint32 index = 0; index < quint32{ driverCount } + itemCount; index++)
    {
        places.push_back(parser.ReadLe64());
    }
    for(size_t index = 0; index < places.size(); index++)
    {
        const quint64 end = index + 1 < places.size() ? places[index + 1] : static_cast<quint64>(image.size);
        if(places[index] >= end || end > static_cast<quint64>(image.size))
        {
            ThrowDamaged();
        }
        const NView item = image.Cut(static_cast<qsizetype>(places[index]), static_cast<qsizetype>(end - places[index]));
        if(index < driverCount)
        {
            AddFile(folder + QStringLiteral("Driver %1.efi").arg(index + 1), item);
            continue;
        }
        parser.Seek(places[index]);
        const quint32 version = parser.ReadLe32();
        const QString guid = NFirmwareParts::ToText(parser.ReadBytes(NFirmwareParts::GUID_SIZE));
        parser.Skip(sizeof(quint32)); // the number of the image
        const quint32 size = parser.ReadLe32();
        parser.Skip(sizeof(quint32));
        parser.Skip((version >= 2 ? DEVICE_SIZE : 0) + (version >= 3 ? SUPPORT_SIZE : 0));
        NView payload = image.Cut(static_cast<qsizetype>(parser.GetPos()), static_cast<qsizetype>(size));

        // A signature can come first, and then a small header about the version.
        constexpr quint16 SIGNATURE_KIND = 0x0EF1;
        constexpr qsizetype COUNTER_SIZE = 8;
        constexpr quint32 VERSION_MAGIC = 0x3153534D;
        const QByteArray start = payload.Peek(0, COUNTER_SIZE + 8);
        if(start.size() == COUNTER_SIZE + 8 && qFromLittleEndian<quint16>(start.constData() + COUNTER_SIZE + 6) == SIGNATURE_KIND)
        {
            payload = payload.From(COUNTER_SIZE + static_cast<qsizetype>(qFromLittleEndian<quint32>(start.constData() + COUNTER_SIZE)));
        }
        const QByteArray head = payload.Peek(0, 8);
        if(head.size() == 8 && qFromLittleEndian<quint32>(head.constData()) == VERSION_MAGIC)
        {
            payload = payload.From(static_cast<qsizetype>(qFromLittleEndian<quint32>(head.constData() + 4)));
        }
        const QByteArray bytes = payload.ToBytes();
        if(IsImage(bytes.left(AREA_HEAD), static_cast<quint64>(bytes.size())) || FindVolume(bytes, 0))
        {
            ParseImage({ bytes, 0, bytes.size() }, folder + guid + QLatin1Char('/'));
        }
        else
        {
            AddFile(folder + guid + QStringLiteral(".bin"), payload);
        }
    }
}

void NFirmwareParser::ParseImage(const NView& image, const QString& folder)
{
    const QList<NArea> areas = ReadAreas(image.Peek(0, AREA_HEAD), static_cast<quint64>(image.size));
    if(!areas.isEmpty())
    {
        for(const NArea& area : areas)
        {
            const NView part = image.Cut(static_cast<qsizetype>(area.start), static_cast<qsizetype>(area.size));
            const QByteArray bytes = part.ToBytes();
            if(FindVolume(bytes, 0))
            {
                ParseImage({ bytes, 0, bytes.size() }, folder + area.name + QLatin1Char('/'));
            }
            else
            {
                AddFile(folder + area.name + QStringLiteral(".bin"), part);
            }
        }
        return;
    }

    // Everything between the volumes becomes a file, unless it is free.
    const QByteArray bytes = image.ToBytes();
    const auto addGap = [&](qsizetype start, qsizetype end)
    {
        // The last one shows how large the image is.
        const NView gap = image.Cut(start, end - start);
        if(gap.size > 0 && (end == image.size || !gap.IsEmpty() || gap.Peek(0, 1).front() == '\0'))
        {
            AddFile(folder + QStringLiteral("Data ") + ToHex(static_cast<quint64>(start)) + QStringLiteral(".bin"), gap);
        }
    };
    qsizetype position = 0;
    std::optional<qsizetype> place = FindVolume(bytes, 0);
    while(place)
    {
        const NView rest = image.From(*place);
        const NVolumeHead head = *ReadVolumeHead(rest);
        if(NFirmwareParts::IsFileSystem(head.guid))
        {
            addGap(position, *place);
            const bool isAlone = *place == 0 && head.size == image.size;
            ParseVolume(rest.Cut(0, head.size), isAlone ? folder : folder + QStringLiteral("Volume ") + ToHex(static_cast<quint64>(*place)) + QLatin1Char('/'));
            position = *place + head.size;
        }
        place = FindVolume(bytes, *place + std::max(head.size, FILE_ALIGNMENT));
    }
    addGap(position, image.size);
}

void NFirmwareParser::ParseVolume(const NView& volume, const QString& folder)
{
    constexpr qsizetype HEADER_SIZE = 24;
    constexpr qsizetype LARGE_HEADER_SIZE = 32;
    constexpr quint8 IS_LARGE = 0x01;
    constexpr quint8 IS_DELETED = 0x30;
    const std::optional<NVolumeHead> head = ReadVolumeHead(volume);
    if(!head)
    {
        ThrowDamaged();
    }
    const quint8 emptyByte = (head->attributes & EMPTY_IS_ONE) != 0 ? 0xFF : 0;
    QList<NFirmwareParts::NRow> rows;
    rows.push_back({ NFirmwareParts::VOLUME_ROW, head->guid, QStringLiteral("volume"), head->attributes, { NFirmwareParts::SIZE_FACT + ToHex(static_cast<quint64>(head->size)), NFirmwareParts::BLOCK_FACT + ToHex(head->blockSize), NFirmwareParts::REVISION_FACT + QString::number(head->revision) } });
    if(!head->name.isEmpty())
    {
        rows.front().parts.push_back(NFirmwareParts::NAME_FACT + head->name);
    }
    for(const auto& [key, bytes] : { std::pair(NFirmwareParts::START_FACT, head->start), std::pair(NFirmwareParts::EXTRA_FACT, head->extra) })
    {
        if(!bytes.isEmpty())
        {
            rows.front().parts.push_back(key + QString::fromLatin1(bytes.toHex()));
        }
    }
    QSet<QString> names{ QString(NFirmwareParts::TABLE_NAME) };
    qsizetype position = head->headerSize;
    while(position + HEADER_SIZE <= volume.size)
    {
        const QByteArray header = volume.Peek(position, LARGE_HEADER_SIZE);
        const QByteArrayView fixed = QByteArrayView(header).first(HEADER_SIZE);
        if(std::ranges::all_of(fixed, [emptyByte](char value)
                               {
                                   return static_cast<quint8>(value) == emptyByte;
                               }))
        {
            break; // free space
        }
        const quint8 type = static_cast<quint8>(fixed[18]);
        const quint8 attributes = static_cast<quint8>(fixed[19]);
        const quint8 state = static_cast<quint8>(fixed[23]) ^ emptyByte;
        const bool isLarge = (attributes & IS_LARGE) != 0 && head->guid != NFirmwareParts::FILES_2 && header.size() == LARGE_HEADER_SIZE;
        const qsizetype headerSize = isLarge ? LARGE_HEADER_SIZE : HEADER_SIZE;
        const quint64 size = isLarge ? qFromLittleEndian<quint64>(header.constData() + HEADER_SIZE) : qFromLittleEndian<quint32>(header.constData() + 20) & 0xFFFFFF;
        quint8 sum = 0;
        for(qsizetype index = 0; index < headerSize; index++)
        {
            // Without the sum of the data and the state
            sum = static_cast<quint8>(sum + (index == 17 || index == 23 ? 0 : static_cast<quint8>(header[index])));
        }
        if((sum != 0 && !IS_FUZZING) || size < static_cast<quint64>(headerSize) || size > static_cast<quint64>(volume.size - position))
        {
            break; // not a file any more
        }
        const NView body = volume.Cut(position + headerSize, static_cast<qsizetype>(size) - headerSize);
        if(type != NFirmwareParts::PAD_FILE && (state & IS_DELETED) == 0)
        {
            NFirmwareParts::NRow row;
            row.guid = NFirmwareParts::ToText(header.left(NFirmwareParts::GUID_SIZE));
            row.type = NFirmwareParts::GetTypeName(type);
            row.attributes = attributes;
            QList<NFirmwareParts::NRow> inner;
            ParseFile(body, folder, type, names, row, inner);
            rows.push_back(row);
            rows += inner;
        }
        position = AlignUp(position + static_cast<qsizetype>(size), FILE_ALIGNMENT);
    }
    AddFile(folder + NFirmwareParts::TABLE_NAME, NFirmwareParts::MakeTable(rows));
}

void NFirmwareParser::ParseFile(const NView& body, const QString& folder, quint8 type, QSet<QString>& names, NFirmwareParts::NRow& row, QList<NFirmwareParts::NRow>& inner)
{
    const std::optional<std::vector<NSection>> sections = type == NFirmwareParts::RAW_FILE ? std::nullopt : ReadSections(body, 0);
    if(!sections || sections->empty())
    {
        row.name = MakeUnique(row.guid + QStringLiteral(".bin"), names);
        AddFile(folder + row.name, body);
        return;
    }
    const QString name = FindName(*sections);
    row.name = MakeUnique(IsFileName(name) ? name : row.guid, names);
    AddSections(*sections, folder + row.name + QLatin1Char('/'), row.name, row.name, row.parts, inner);
}

QString NFirmwareParser::FindName(const std::vector<NSection>& sections)
{
    QString name;
    for(const NSection& section : sections)
    {
        if(section.kind == static_cast<quint8>(NSectionKind::NAME))
        {
            name = ReadText(section.body.ToBytes());
        }
        else if(section.isOpen)
        {
            name = FindName(section.inner);
        }
        if(!name.isEmpty())
        {
            break;
        }
    }
    return name;
}

// name: of the file that the sections belong to
// place: the folder inside of the volume
void NFirmwareParser::AddSections(const std::vector<NSection>& sections, const QString& folder, const QString& name, const QString& place, QStringList& parts, QList<NFirmwareParts::NRow>& rows)
{
    QSet<QString> names{ QString(NFirmwareParts::VERSION_NAME), QString(NFirmwareParts::NAME_NAME) };
    for(const NSection& section : sections)
    {
        const NSectionKind kind = static_cast<NSectionKind>(section.kind);
        const auto suffix = std::ranges::find(NFirmwareParts::GetSuffixes(), kind, &NFirmwareParts::NSuffix::section);
        if(kind == NSectionKind::NAME)
        {
            const QString text = ReadText(section.body.ToBytes());
            if(text != name)
            {
                AddFile(folder + NFirmwareParts::NAME_NAME, text.toUtf8());
            }
            parts.push_back(NFirmwareParts::NAME_PART);
        }
        else if(kind == NSectionKind::VERSION)
        {
            const QByteArray bytes = section.body.ToBytes();
            const quint16 number = bytes.size() >= 2 ? qFromLittleEndian<quint16>(bytes.constData()) : quint16{ 0 };
            AddFile(folder + NFirmwareParts::VERSION_NAME, (ReadText(bytes.mid(2)) + (number != 0 ? QLatin1Char('\n') + QString::number(number) : QString())).toUtf8());
            parts.push_back(NFirmwareParts::VERSION_NAME);
        }
        else if(section.isOpen)
        {
            const QString inner = MakeUnique(section.folder, names);
            NFirmwareParts::NRow row;
            row.name = place + QLatin1Char('/') + inner;
            row.type = NFirmwareParts::SECTIONS_ROW;
            AddSections(section.inner, folder + inner + QLatin1Char('/'), name, row.name, row.parts, rows);
            rows.push_back(row);
            parts.push_back(inner);
        }
        else if(kind == NSectionKind::VOLUME && ReadVolumeHead(section.body))
        {
            const QString inner = MakeUnique(QStringLiteral("Volume"), names);
            ParseImage(section.body, folder + inner + QLatin1Char('/'));
            parts.push_back(inner);
        }
        else if(kind == NSectionKind::RAW && section.body.IsEmpty())
        {
            parts.push_back(NFirmwareParts::PAD_PART + QString::number(section.body.size) + (section.body.Peek(0, 1).startsWith('\xFF') ? QString(NFirmwareParts::ONES_PAD) : QString()));
        }
        else
        {
            QString file = name;
            QString ending;
            if(suffix != NFirmwareParts::GetSuffixes().end())
            {
                ending = suffix->suffix;
                file = section.guid.isEmpty() ? name : section.guid;
            }
            else if(kind == NSectionKind::RAW)
            {
                // A name such as "notes.txt" says already what it is.
                const QByteArray head = section.body.Peek(0, 16);
                const bool isPicture = head.startsWith("BM") && head.size() == 16 && qFromLittleEndian<quint32>(head.constData() + 2) <= static_cast<quint64>(section.body.size);
                ending = name.contains(QLatin1Char('.')) ? QString() : QLatin1Char('.') + (isPicture ? QStringLiteral("bmp") : NProgramFile::GuessSuffix(head));
            }
            else
            {
                // Everything that is not known, with its header
                file = QStringLiteral("section");
                ending = QStringLiteral(".sect");
            }
            QString unique = file;
            for(int number = 2; names.contains((unique + ending).toLower()); number++)
            {
                unique = file + QLatin1Char(' ') + QString::number(number);
            }
            names.insert((unique + ending).toLower());
            AddFile(folder + unique + ending, section.body);
            parts.push_back(unique + ending);
        }
    }
}

std::optional<std::vector<NFirmwareParser::NSection>> NFirmwareParser::ReadSections(const NView& data, int depth)
{
    constexpr qsizetype HEADER_SIZE = 4;
    constexpr qsizetype LARGE_HEADER_SIZE = 8;
    constexpr quint32 LARGE_SIZE = 0xFFFFFF;
    std::vector<NSection> sections;
    qsizetype position = 0;
    while(position + HEADER_SIZE <= data.size)
    {
        const QByteArray header = data.Peek(position, LARGE_HEADER_SIZE);
        const quint32 first = qFromLittleEndian<quint32>(header.constData());
        const quint32 smallSize = first & LARGE_SIZE;
        const bool isLarge = smallSize == LARGE_SIZE && header.size() == LARGE_HEADER_SIZE;
        const quint32 size = isLarge ? qFromLittleEndian<quint32>(header.constData() + HEADER_SIZE) : smallSize;
        const qsizetype headerSize = isLarge ? LARGE_HEADER_SIZE : HEADER_SIZE;
        const quint8 kind = static_cast<quint8>(first >> 24);
        if(size < static_cast<quint64>(headerSize) || size > static_cast<quint64>(data.size - position) || kind == 0)
        {
            if(data.From(position).IsEmpty())
            {
                break; // some space at the end
            }
            return std::nullopt;
        }
        if(++this->partCount > MAX_PARTS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const NView whole = data.Cut(position, static_cast<qsizetype>(size));
        NSection section;
        section.kind = kind;
        section.body = whole.From(headerSize);
        OpenSection(section, whole, headerSize, depth);
        sections.push_back(std::move(section));
        position = AlignUp(position + static_cast<qsizetype>(size), SECTION_ALIGNMENT);
    }
    return sections;
}

void NFirmwareParser::OpenSection(NSection& section, const NView& whole, qsizetype headerSize, int depth)
{
    constexpr qsizetype GUIDED_SIZE = NFirmwareParts::GUID_SIZE + 4;
    constexpr quint16 NEEDS_WORK = 1;
    constexpr qsizetype PACKED_SIZE = 5;
    constexpr quint8 CUSTOM = 2;
    const QByteArray fields = section.body.Peek(0, GUIDED_SIZE);
    const auto packings = NFirmwareParts::GetPackings();
    switch(static_cast<NSectionKind>(section.kind))
    {
    case NSectionKind::GUIDED:
        if(fields.size() == GUIDED_SIZE && depth < MAX_DEPTH)
        {
            section.guid = NFirmwareParts::ToText(fields.left(NFirmwareParts::GUID_SIZE));
            const quint16 offset = qFromLittleEndian<quint16>(fields.constData() + NFirmwareParts::GUID_SIZE);
            const quint16 attributes = qFromLittleEndian<quint16>(fields.constData() + NFirmwareParts::GUID_SIZE + 2);
            if(offset < headerSize + GUIDED_SIZE || offset > whole.size)
            {
                break;
            }
            const auto packing = std::ranges::find(packings, section.guid, &NFirmwareParts::NPacking::guid);
            const NView data = whole.From(offset);
            if(packing != packings.end())
            {
                section.isOpen = OpenPacked(section, *packing, data, depth);
            }
            else if((attributes & NEEDS_WORK) == 0)
            {
                // Something about the data, such as a signature, comes before it.
                std::optional<std::vector<NSection>> inner = ReadSections(data, depth + 1);
                section.isOpen = inner.has_value();
                section.inner = std::move(inner).value_or(std::vector<NSection>());
                section.folder = section.guid;
            }
        }
        break;
    case NSectionKind::PACKED:
        if(fields.size() >= PACKED_SIZE && depth < MAX_DEPTH)
        {
            const quint8 number = static_cast<quint8>(fields[4]);
            const NView data = section.body.From(PACKED_SIZE);
            for(const NFirmwareParts::NPacking& packing : packings)
            {
                // The same number stands for two ways. Only the right one gives sections.
                if(!section.isOpen && packing.guid.isEmpty() && packing.number == number)
                {
                    section.isOpen = OpenPacked(section, packing, number == CUSTOM && data.Peek(0, 1).startsWith('\0') ? data.From(4) : data, depth);
                }
            }
        }
        break;
    case NSectionKind::FREE_FORM:
        if(fields.size() == GUIDED_SIZE)
        {
            section.guid = NFirmwareParts::ToText(fields.left(NFirmwareParts::GUID_SIZE));
            section.body = section.body.From(NFirmwareParts::GUID_SIZE);
        }
        break;
    default:
        break;
    }
    const auto suffix = std::ranges::find(NFirmwareParts::GetSuffixes(), static_cast<NSectionKind>(section.kind), &NFirmwareParts::NSuffix::section);
    const bool isKnown = suffix != NFirmwareParts::GetSuffixes().end() || section.kind == static_cast<quint8>(NSectionKind::RAW) || section.kind == static_cast<quint8>(NSectionKind::NAME) || section.kind == static_cast<quint8>(NSectionKind::VERSION) || section.kind == static_cast<quint8>(NSectionKind::VOLUME);
    if(!isKnown && !section.isOpen)
    {
        section.body = whole;
    }
}

bool NFirmwareParser::OpenPacked(NSection& section, const NFirmwareParts::NPacking& packing, const NView& packed, int depth)
{
    bool isOpen = false;
    try
    {
        const QByteArray data = NFirmwareCodec::Unpack(packing.method, packed.ToBytes(), MAX_UNPACKED - this->unpackedSize);
        this->unpackedSize += static_cast<quint64>(data.size());
        std::optional<std::vector<NSection>> inner = ReadSections({ data, 0, data.size() }, depth + 1);
        if(inner && !inner->empty())
        {
            section.inner = std::move(*inner);
            section.folder = packing.name;
            isOpen = true;
        }
    }
    catch(const NArchiveError& error)
    {
        // The section is then a file as it is.
        if(error.GetKind() == NArchiveErrorKind::TOO_LARGE || error.GetKind() == NArchiveErrorKind::CANCELED)
        {
            throw;
        }
    }
    return isOpen;
}

}
