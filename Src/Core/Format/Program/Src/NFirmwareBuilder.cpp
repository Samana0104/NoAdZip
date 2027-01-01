#include "NFirmwareBuilder.h"

#include <QUuid>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NFirmwareCodec.h"
#include "NFirmwareParser.h"

namespace NoAdZip
{

namespace
{

using NSectionKind = NFirmwareParts::NSection;

constexpr char EMPTY = '\xFF';
constexpr quint64 MAX_IMAGE = 512ULL * 1024 * 1024;
constexpr qsizetype FILE_ALIGNMENT = 8;
constexpr qsizetype SECTION_ALIGNMENT = 4;
constexpr qsizetype VOLUME_ALIGNMENT = 16;
constexpr qsizetype FILE_HEADER = 24;
constexpr qsizetype LARGE_FILE_HEADER = 32;
constexpr qsizetype SECTION_HEADER = 4;
constexpr qsizetype LARGE_LIMIT = 0xFFFFFF;
constexpr quint32 EMPTY_IS_ONE = 0x800;
constexpr QLatin1StringView LAST_FILE{ "1BA0062E-C779-4582-8566-336AE8F78F09" }; // processors start in it, at the end of a volume
constexpr QLatin1StringView PACKED_FILE{ "9E21FD93-9C72-4C15-8C4B-E77F1DB2D792" };
constexpr QLatin1StringView DESCRIPTOR("Descriptor.bin");
constexpr QLatin1StringView DATA_SUFFIX(".bin");

[[nodiscard]] constexpr qsizetype AlignUp(qsizetype value, qsizetype unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] const NPackNode* FindChild(const NPackNode& folder, QAnyStringView name)
{
    const auto found = std::ranges::find_if(folder.children, [name](const NPackNode* child)
                                            {
                                                return QAnyStringView::compare(child->name, name) == 0;
                                            });
    return found == folder.children.end() ? nullptr : *found;
}

// The place in names such as "Volume 0x00001000"
[[nodiscard]] std::optional<qsizetype> ReadPlace(const NPackNode& node)
{
    constexpr QLatin1StringView VOLUME("Volume 0x");
    constexpr QLatin1StringView DATA("Data 0x");
    constexpr int HEX = 16;
    const QString name = node.name;
    QString digits;
    if(node.IsDirectory() && name.startsWith(VOLUME))
    {
        digits = name.sliced(VOLUME.size());
    }
    else if(!node.IsDirectory() && name.startsWith(DATA) && name.endsWith(DATA_SUFFIX))
    {
        digits = name.sliced(DATA.size()).chopped(DATA_SUFFIX.size());
    }
    bool isNumber = false;
    const qulonglong place = digits.toULongLong(&isNumber, HEX);
    return isNumber && place < MAX_IMAGE ? std::optional(static_cast<qsizetype>(place)) : std::nullopt;
}

// Without the number that makes a name unique
[[nodiscard]] QString RemoveNumber(const QString& name)
{
    const qsizetype space = name.lastIndexOf(QLatin1Char(' '));
    bool isNumber = false;
    name.sliced(space + 1).toUInt(&isNumber);
    return space > 0 && isNumber ? name.first(space) : name;
}

[[nodiscard]] QString RemoveSuffix(const QString& name)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    return dot > 0 ? name.first(dot) : name;
}

[[nodiscard]] const NFirmwareParts::NSuffix* FindSuffix(const QString& name)
{
    const auto suffixes = NFirmwareParts::GetSuffixes();
    const auto found = std::ranges::find_if(suffixes, [&name](const NFirmwareParts::NSuffix& suffix)
                                            {
                                                return name.endsWith(suffix.suffix, Qt::CaseInsensitive);
                                            });
    return found == suffixes.end() ? nullptr : &*found;
}

// The same name always gets the same GUID.
[[nodiscard]] QByteArray MakeGuid(const QString& name)
{
    const QByteArray given = NFirmwareParts::FromText(RemoveNumber(name));
    const QByteArray made = NFirmwareParts::FromText(QUuid::createUuidV5(QUuid::fromString(PACKED_FILE), name).toString(QUuid::WithoutBraces));
    return given.isEmpty() ? made : given;
}

[[nodiscard]] quint8 GetProgramType(const QByteArray& program)
{
    constexpr qsizetype HEADER_PLACE = 60;
    constexpr qsizetype SUBSYSTEM_PLACE = 92;
    constexpr quint16 APPLICATION = 10;
    quint8 type = NFirmwareParts::DRIVER_FILE;
    if(program.startsWith("MZ") && program.size() >= HEADER_PLACE + 4)
    {
        const qsizetype place = static_cast<qsizetype>(qFromLittleEndian<quint32>(program.constData() + HEADER_PLACE)) + SUBSYSTEM_PLACE;
        if(place + 2 <= program.size() && qFromLittleEndian<quint16>(program.constData() + place) == APPLICATION)
        {
            type = NFirmwareParts::PROGRAM_FILE;
        }
    }
    return type;
}

[[nodiscard]] QByteArray WriteSection(NSectionKind kind, const QByteArray& body)
{
    constexpr qsizetype LARGE_SECTION_HEADER = 8;
    constexpr unsigned KIND_SHIFT = 24;
    const bool isLarge = body.size() + SECTION_HEADER >= LARGE_LIMIT;
    const qsizetype size = body.size() + (isLarge ? LARGE_SECTION_HEADER : SECTION_HEADER);
    NByteBuilder out;
    out.AddLe(static_cast<quint32>(isLarge ? LARGE_LIMIT : size) | (static_cast<quint32>(kind) << KIND_SHIFT));
    if(isLarge)
    {
        out.AddLe(static_cast<quint32>(size));
    }
    return QByteArray(out.GetBytes()) + body;
}

// The fields come before the data, which starts at the offset that is among them.
[[nodiscard]] QByteArray WriteGuided(const QByteArray& guid, quint16 attributes, const QByteArray& fields, const QByteArray& data)
{
    constexpr qsizetype GUIDED_FIELDS = NFirmwareParts::GUID_SIZE + 4;
    const qsizetype bodySize = GUIDED_FIELDS + fields.size() + data.size();
    const qsizetype headerSize = bodySize + SECTION_HEADER >= LARGE_LIMIT ? SECTION_HEADER * 2 : SECTION_HEADER;
    NByteBuilder out;
    out.AddBytes(guid);
    out.AddLe(static_cast<quint16>(headerSize + GUIDED_FIELDS + fields.size()));
    out.AddLe(attributes);
    const QByteArray section = WriteSection(NSectionKind::GUIDED, QByteArray(out.GetBytes()) + fields + data);
    return section;
}

[[nodiscard]] QByteArray WriteText(const QString& text)
{
    NByteBuilder out;
    for(const QChar letter : text)
    {
        out.AddLe(static_cast<quint16>(letter.unicode()));
    }
    out.AddLe(quint16{ 0 });
    return QByteArray(out.GetBytes());
}

// The first line is the text, and the second one a number.
[[nodiscard]] QByteArray WriteVersion(const QByteArray& file)
{
    const QStringList lines = QString::fromUtf8(file).split(QLatin1Char('\n'));
    NByteBuilder out;
    out.AddLe(static_cast<quint16>(lines.value(1).trimmed().toUShort()));
    return QByteArray(out.GetBytes()) + WriteText(lines.first().trimmed());
}

// What the data of a file has to be aligned to
[[nodiscard]] qsizetype GetAlignment(quint8 attributes)
{
    constexpr quint8 IS_LARGER = 0x02;
    constexpr quint8 MASK = 7;
    constexpr unsigned SHIFT = 3;
    constexpr qsizetype KIB = 1024;
    constexpr std::array<qsizetype, 8> SMALL{ 1, 16, 128, 512, KIB, 4 * KIB, 32 * KIB, 64 * KIB };
    constexpr qsizetype FIRST_LARGE = 128 * KIB;
    const quint8 index = (attributes >> SHIFT) & MASK;
    return (attributes & IS_LARGER) != 0 ? FIRST_LARGE << index : SMALL[index];
}

[[nodiscard]] QByteArray WriteFile(const QByteArray& guid, quint8 type, quint8 attributes, const QByteArray& body, bool isOne)
{
    constexpr quint8 IS_LARGE = 0x01;
    constexpr quint8 HAS_SUM = 0x40;
    constexpr quint8 NO_SUM = 0xAA;
    constexpr quint8 IS_THERE = 0x07; // the header, the data, and the file as a whole are complete
    constexpr qsizetype SUM_PLACE = 16;
    constexpr qsizetype DATA_SUM_PLACE = 17;
    constexpr qsizetype STATE_PLACE = 23;
    constexpr unsigned TYPE_SHIFT = 16;
    constexpr unsigned ATTRIBUTES_SHIFT = 24;
    const bool isLarge = body.size() + FILE_HEADER > LARGE_LIMIT;
    const qsizetype size = body.size() + (isLarge ? LARGE_FILE_HEADER : FILE_HEADER);
    const quint8 flags = isLarge ? attributes | IS_LARGE : attributes & ~IS_LARGE;
    NByteBuilder out;
    out.AddBytes(guid);
    out.AddLe((quint32{ flags } << ATTRIBUTES_SHIFT) | (quint32{ type } << TYPE_SHIFT));
    out.AddLe(isLarge ? quint32{ 0 } : static_cast<quint32>(size));
    if(isLarge)
    {
        out.AddLe(static_cast<quint64>(size));
    }
    const auto getSum = [](const QByteArray& bytes)
    {
        const quint8 sum = std::accumulate(bytes.begin(), bytes.end(), quint8{ 0 }, [](quint8 total, char value)
                                           {
                                               return static_cast<quint8>(total + static_cast<quint8>(value));
                                           });
        return static_cast<char>(-sum);
    };
    QByteArray file(out.GetBytes());
    file[SUM_PLACE] = getSum(file);
    file[DATA_SUM_PLACE] = (flags & HAS_SUM) != 0 ? getSum(body) : static_cast<char>(NO_SUM);
    file[STATE_PLACE] = static_cast<char>(isOne ? ~IS_THERE : IS_THERE);
    return file + body;
}

// The value of a fact about the volume, or an empty text
[[nodiscard]] QString FindFact(const NFirmwareParts::NRow& row, QLatin1StringView key)
{
    QString value;
    for(const QString& part : row.parts)
    {
        if(part.startsWith(key))
        {
            value = part.sliced(key.size());
        }
    }
    return value;
}

[[nodiscard]] qsizetype ReadNumber(const QString& text)
{
    const qulonglong number = text.toULongLong(nullptr, 0);
    if(number > MAX_IMAGE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return static_cast<qsizetype>(number);
}

}

NFirmwareBuilder::NFirmwareBuilder(const NPackInput& input, NPackLevel level)
    : input(input)
    , level(level)
{
}

QByteArray NFirmwareBuilder::MakeImage(const NPackNode& folder) const
{
    const NPackNode* const descriptor = FindChild(folder, DESCRIPTOR);
    const bool isPlaced = std::ranges::any_of(folder.children, [](const NPackNode* child)
                                              {
                                                  return ReadPlace(*child).has_value();
                                              });
    QByteArray image;
    if(descriptor && !descriptor->IsDirectory())
    {
        image = MakeAreas(folder, *descriptor);
    }
    else if(isPlaced)
    {
        image = MakePlaced(folder);
    }
    else
    {
        image = MakeVolume(folder);
    }
    return image;
}

QByteArray NFirmwareBuilder::MakeAreas(const NPackNode& folder, const NPackNode& descriptor) const
{
    const QList<NFirmwareParser::NArea> areas = NFirmwareParser::ReadAreas(this->input.Read(*descriptor.item, MAX_IMAGE), MAX_IMAGE);
    if(areas.isEmpty())
    {
        ThrowUnsupported(descriptor.name);
    }
    QByteArray image(static_cast<qsizetype>(areas.back().start + areas.back().size), EMPTY);
    for(const NPackNode* const child : folder.children)
    {
        const QString name = child->IsDirectory() || !child->name.endsWith(DATA_SUFFIX) ? child->name : child->name.chopped(DATA_SUFFIX.size());
        const auto area = std::ranges::find(areas, name, &NFirmwareParser::NArea::name);
        if(area == areas.end())
        {
            ThrowUnsupported(child->name);
        }
        const QByteArray data = child->IsDirectory() ? MakeImage(*child) : this->input.Read(*child->item, MAX_IMAGE);
        if(static_cast<quint64>(data.size()) > area->size)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        std::ranges::copy(data, image.begin() + static_cast<qsizetype>(area->start));
    }
    return image;
}

QByteArray NFirmwareBuilder::MakePlaced(const NPackNode& folder) const
{
    std::map<qsizetype, const NPackNode*> parts;
    for(const NPackNode* const child : folder.children)
    {
        const std::optional<qsizetype> place = ReadPlace(*child);
        if(!place || !parts.emplace(*place, child).second)
        {
            ThrowUnsupported(child->name);
        }
    }
    QByteArray image;
    for(const auto& [place, child] : parts)
    {
        if(place < image.size())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE); // the part before grew into this one
        }
        image.resize(place, EMPTY);
        image += child->IsDirectory() ? MakeImage(*child) : this->input.Read(*child->item, MAX_IMAGE);
    }
    return image;
}

QByteArray NFirmwareBuilder::MakeVolume(const NPackNode& folder) const
{
    const NPackNode* const table = FindChild(folder, NFirmwareParts::TABLE_NAME);
    NRows rows;
    std::vector<const NPackNode*> nodes;
    if(table && !table->IsDirectory())
    {
        for(const NRow& row : NFirmwareParts::ReadTable(this->input.Read(*table->item, MAX_IMAGE)))
        {
            const NPackNode* const node = FindChild(folder, row.name);
            if(node && !rows.contains(row.name))
            {
                nodes.push_back(node);
            }
            rows.insert(row.name, row);
        }
    }
    for(const NPackNode* const child : folder.children)
    {
        if(child != table && !rows.contains(child->name))
        {
            nodes.push_back(child);
        }
    }
    std::vector<NFile> files;
    files.reserve(nodes.size());
    for(const NPackNode* const node : nodes)
    {
        files.push_back(MakeFile(*node, rows));
    }
    const QByteArray volume = MakeVolume(rows.value(NFirmwareParts::VOLUME_ROW), files);
    return volume;
}

QByteArray NFirmwareBuilder::MakeVolume(const NRow& volume, const std::vector<NFile>& files)
{
    constexpr quint32 DEFAULT_ATTRIBUTES = 0x0004FEFF; // can be read and written, and empty bits are one
    constexpr qsizetype DEFAULT_BLOCK = 4096;
    constexpr quint8 REVISION = 2;
    constexpr quint16 HEADER_SIZE = 72; // with one kind of blocks
    constexpr qsizetype MAX_BLOCK = 16 * 1024 * 1024;
    const quint32 attributes = volume.guid.isEmpty() ? DEFAULT_ATTRIBUTES : static_cast<quint32>(volume.attributes);
    const bool isOne = (attributes & EMPTY_IS_ONE) != 0;
    const char emptyByte = isOne ? EMPTY : '\0';
    const qsizetype givenBlock = ReadNumber(FindFact(volume, NFirmwareParts::BLOCK_FACT));
    const qsizetype blockSize = givenBlock > 0 && givenBlock <= MAX_BLOCK ? givenBlock : DEFAULT_BLOCK;
    const QByteArray padGuid(NFirmwareParts::GUID_SIZE, EMPTY);

    // The files, each behind a pad that gives it its place
    QByteArray image(HEADER_SIZE, '\0');
    const auto alignFile = [&image, emptyByte]
    {
        image.resize(AlignUp(image.size(), FILE_ALIGNMENT), emptyByte);
    };
    const auto moveTo = [&](qsizetype place)
    {
        if(place > image.size())
        {
            image += WriteFile(padGuid, NFirmwareParts::PAD_FILE, 0, QByteArray(place - image.size() - FILE_HEADER, emptyByte), isOne);
        }
    };
    const QByteArray name = NFirmwareParts::FromText(FindFact(volume, NFirmwareParts::NAME_FACT));
    if(!name.isEmpty())
    {
        const QByteArray extra = QByteArray::fromHex(FindFact(volume, NFirmwareParts::EXTRA_FACT).toLatin1());
        NByteBuilder header;
        header.AddBytes(name);
        header.AddLe(static_cast<quint32>(NFirmwareParts::GUID_SIZE + static_cast<qsizetype>(sizeof(quint32)) + extra.size()));
        header.AddBytes(extra);
        image += WriteFile(padGuid, NFirmwareParts::PAD_FILE, 0, QByteArray(header.GetBytes()), isOne);
    }
    const QByteArray lastGuid = NFirmwareParts::FromText(LAST_FILE);
    const NFile* last = nullptr;
    bool hasLarge = false;
    for(const NFile& file : files)
    {
        if(file.guid == lastGuid)
        {
            last = &file;
            continue;
        }
        alignFile();
        const bool isLarge = file.body.size() + FILE_HEADER > LARGE_LIMIT;
        const qsizetype headerSize = isLarge ? LARGE_FILE_HEADER : FILE_HEADER;
        const qsizetype alignment = GetAlignment(file.attributes);
        qsizetype place = AlignUp(image.size() + headerSize, alignment) - headerSize;
        while(place != image.size() && place < image.size() + FILE_HEADER)
        {
            place += std::max(alignment, FILE_ALIGNMENT);
        }
        moveTo(place);
        image += WriteFile(file.guid, file.type, file.attributes, file.body, isOne);
        hasLarge = hasLarge || isLarge;
        if(static_cast<quint64>(image.size()) > MAX_IMAGE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    alignFile();

    // The size stays as it was if everything fits.
    const QByteArray lastFile = last ? WriteFile(last->guid, last->type, last->attributes, last->body, isOne) : QByteArray();
    const qsizetype neededSize = image.size() + (last ? FILE_HEADER + AlignUp(lastFile.size(), FILE_ALIGNMENT) : 0);
    const qsizetype givenSize = ReadNumber(FindFact(volume, NFirmwareParts::SIZE_FACT));
    const qsizetype lastPlace = givenSize - lastFile.size();
    const bool isExact = last && lastPlace == image.size();
    const qsizetype size = givenSize >= neededSize || isExact ? givenSize : AlignUp(neededSize, blockSize);
    if(last)
    {
        moveTo(size - lastFile.size());
        image += lastFile;
    }
    image.resize(size, emptyByte);

    const bool isLargeKind = hasLarge && (volume.guid.isEmpty() || volume.guid == NFirmwareParts::FILES_2);
    const QByteArray kind = NFirmwareParts::FromText(isLargeKind ? QString(NFirmwareParts::FILES_3) : volume.guid.isEmpty() ? QString(NFirmwareParts::FILES_2)
                                                                                                                            : volume.guid);
    QByteArray start = QByteArray::fromHex(FindFact(volume, NFirmwareParts::START_FACT).toLatin1());
    start.resize(NFirmwareParts::GUID_SIZE, '\0');
    const QString revision = FindFact(volume, NFirmwareParts::REVISION_FACT);
    NByteBuilder header;
    header.AddBytes(start);
    header.AddBytes(kind);
    header.AddLe(static_cast<quint64>(size));
    header.AddBytes(QByteArrayLiteral("_FVH"));
    header.AddLe(attributes);
    header.AddLe(HEADER_SIZE);
    const size_t sumPlace = header.GetBytes().size();
    header.AddLe(quint16{ 0 });
    header.AddLe(static_cast<quint16>(name.isEmpty() ? 0 : HEADER_SIZE + FILE_HEADER));
    header.AddU8(0);
    header.AddU8(revision.isEmpty() ? REVISION : static_cast<quint8>(revision.toUShort()));
    header.AddLe(static_cast<quint32>(size / blockSize));
    header.AddLe(static_cast<quint32>(blockSize));
    header.AddLe(quint64{ 0 }); // the end of the kinds of blocks
    quint16 sum = 0;
    for(size_t place = 0; place < header.GetBytes().size(); place += 2)
    {
        sum = static_cast<quint16>(sum + qFromLittleEndian<quint16>(header.GetBytes().data() + place));
    }
    std::array<quint8, 2> sumBytes{};
    qToLittleEndian(static_cast<quint16>(-sum), sumBytes.data());
    header.SetBytes(sumPlace, sumBytes);
    std::ranges::copy(header.GetBytes(), image.begin());
    return image;
}

NFirmwareBuilder::NFile NFirmwareBuilder::MakeFile(const NPackNode& node, const NRows& rows) const
{
    constexpr quint8 EARLY_FILE = 0x06;
    const auto row = rows.find(node.name);
    const bool isKnown = row != rows.end();
    const bool isPlain = !node.IsDirectory();
    const QString name = isPlain ? RemoveSuffix(node.name) : node.name;
    NFile file;
    if(isPlain)
    {
        const QByteArray data = this->input.Read(*node.item, MAX_IMAGE);
        const NFirmwareParts::NSuffix* const suffix = FindSuffix(node.name);
        if(isKnown || !NFirmwareParts::FromText(name).isEmpty())
        {
            file.type = NFirmwareParts::RAW_FILE;
            file.body = data;
        }
        else if(suffix && suffix->section == NSectionKind::PROGRAM)
        {
            file.type = GetProgramType(data);
            file.body = WriteSection(NSectionKind::PROGRAM, data);
        }
        else
        {
            file.type = NFirmwareParts::FREE_FILE;
            file.body = WriteSection(NSectionKind::RAW, data);
        }
        if(file.type != NFirmwareParts::RAW_FILE)
        {
            file.body.resize(AlignUp(file.body.size(), SECTION_ALIGNMENT), '\0');
            file.body += WriteSection(NSectionKind::NAME, WriteText(file.type == NFirmwareParts::FREE_FILE ? node.name : name));
        }
    }
    else
    {
        file.type = NFirmwareParts::FREE_FILE;
        for(const NPackNode* const child : node.children)
        {
            const NFirmwareParts::NSuffix* const suffix = FindSuffix(child->name);
            if(!isKnown && child->IsDirectory())
            {
                file.type = NFirmwareParts::VOLUME_FILE;
            }
            else if(!isKnown && suffix && (suffix->section == NSectionKind::EARLY_NEEDS || suffix->section == NSectionKind::SHORT_PROGRAM))
            {
                file.type = EARLY_FILE;
                break;
            }
            else if(!isKnown && suffix && suffix->section == NSectionKind::PROGRAM)
            {
                file.type = GetProgramType(this->input.Read(*child->item, MAX_IMAGE));
            }
        }
        file.body = MakeSections(node, node.name, node.name, rows);
    }
    file.guid = isKnown ? NFirmwareParts::FromText(row->guid) : QByteArray();
    if(file.guid.isEmpty())
    {
        file.guid = MakeGuid(name);
    }
    if(isKnown)
    {
        file.type = NFirmwareParts::FindType(row->type).value_or(file.type);
        file.attributes = static_cast<quint8>(row->attributes);
    }
    return file;
}

QByteArray NFirmwareBuilder::MakeSections(const NPackNode& folder, const QString& path, const QString& name, const NRows& rows) const
{
    const auto row = rows.find(path);
    QStringList parts = row == rows.end() ? QStringList() : row->parts;
    const bool isNew = parts.isEmpty();

    // What the table does not know: what a driver needs comes first, and the name and the version last.
    const auto getRank = [](const QString& part)
    {
        const NFirmwareParts::NSuffix* const suffix = FindSuffix(part);
        const bool isNeed = suffix && (suffix->section == NSectionKind::DRIVER_NEEDS || suffix->section == NSectionKind::EARLY_NEEDS || suffix->section == NSectionKind::MANAGEMENT_NEEDS);
        return isNeed ? 0 : part == NFirmwareParts::NAME_PART || part == NFirmwareParts::VERSION_NAME ? 2
                                                                                                      : 1;
    };
    QStringList others;
    for(const NPackNode* const child : folder.children)
    {
        const QString part = child->name == NFirmwareParts::NAME_NAME ? QString(NFirmwareParts::NAME_PART) : child->name;
        if(!parts.contains(part))
        {
            others.push_back(part);
        }
    }
    if(isNew && path == name && NFirmwareParts::FromText(RemoveNumber(name)).isEmpty() && !others.contains(NFirmwareParts::NAME_PART))
    {
        others.push_back(NFirmwareParts::NAME_PART);
    }
    std::ranges::stable_sort(others, {}, getRank);
    parts += others;

    QByteArray sections;
    for(const QString& part : parts)
    {
        const NPackNode* const child = FindChild(folder, part);
        QByteArray section;
        if(part == NFirmwareParts::NAME_PART)
        {
            const NPackNode* const text = FindChild(folder, NFirmwareParts::NAME_NAME);
            section = WriteSection(NSectionKind::NAME, WriteText(text && !text->IsDirectory() ? QString::fromUtf8(this->input.Read(*text->item, MAX_IMAGE)).trimmed() : name));
        }
        else if(part.startsWith(NFirmwareParts::PAD_PART))
        {
            const bool isOnes = part.endsWith(NFirmwareParts::ONES_PAD);
            const QString size = part.sliced(NFirmwareParts::PAD_PART.size());
            section = WriteSection(NSectionKind::RAW, QByteArray(ReadNumber(isOnes ? size.chopped(NFirmwareParts::ONES_PAD.size()) : size), isOnes ? EMPTY : '\0'));
        }
        else if(child)
        {
            section = MakeSection(*child, path + QLatin1Char('/') + child->name, name, rows);
        }
        else
        {
            continue; // the user took it out
        }
        sections.resize(AlignUp(sections.size(), SECTION_ALIGNMENT), '\0');
        if(isNew && child && child->IsDirectory() && RemoveNumber(child->name) == QStringLiteral("Volume") && (sections.size() + SECTION_HEADER) % VOLUME_ALIGNMENT != 0)
        {
            const qsizetype place = AlignUp(sections.size() + SECTION_HEADER * 2, VOLUME_ALIGNMENT) - SECTION_HEADER;
            sections += WriteSection(NSectionKind::RAW, QByteArray(place - sections.size() - SECTION_HEADER, '\0'));
        }
        sections += section;
    }
    return sections;
}

QByteArray NFirmwareBuilder::MakeSection(const NPackNode& node, const QString& path, const QString& name, const NRows& rows) const
{
    constexpr QLatin1StringView WHOLE(".sect");
    const QString plainName = RemoveNumber(node.name);
    QByteArray section;
    if(node.IsDirectory())
    {
        const NFirmwareParts::NPacking* const packing = NFirmwareParts::FindPacking(plainName);
        const QByteArray guid = NFirmwareParts::FromText(plainName);
        if(packing)
        {
            section = Pack(*packing, MakeSections(node, path, name, rows));
        }
        else if(!guid.isEmpty())
        {
            section = WriteGuided(guid, 0, {}, MakeSections(node, path, name, rows));
        }
        else if(plainName == QStringLiteral("Volume"))
        {
            section = WriteSection(NSectionKind::VOLUME, MakeImage(node));
        }
        else
        {
            ThrowUnsupported(path);
        }
        return section;
    }
    const QByteArray data = this->input.Read(*node.item, MAX_IMAGE);
    const NFirmwareParts::NSuffix* const suffix = FindSuffix(node.name);
    if(node.name == NFirmwareParts::VERSION_NAME)
    {
        section = WriteSection(NSectionKind::VERSION, WriteVersion(data));
    }
    else if(node.name.endsWith(WHOLE))
    {
        section = data;
    }
    else if(suffix)
    {
        const QByteArray guid = suffix->section == NSectionKind::FREE_FORM ? MakeGuid(node.name.chopped(suffix->suffix.size())) : QByteArray();
        section = WriteSection(suffix->section, guid + data);
    }
    else
    {
        section = WriteSection(NSectionKind::RAW, data);
    }
    return section;
}

QByteArray NFirmwareBuilder::Pack(const NFirmwareParts::NPacking& packing, const QByteArray& sections) const
{
    constexpr quint16 NEEDS_WORK = 1;
    constexpr quint16 HAS_SUM = 2;
    const QByteArray packed = NFirmwareCodec::Pack(packing.method, sections, this->level);
    QByteArray section;
    if(packing.guid.isEmpty())
    {
        NByteBuilder fields;
        fields.AddLe(static_cast<quint32>(sections.size()));
        fields.AddU8(packing.number);
        section = WriteSection(NSectionKind::PACKED, QByteArray(fields.GetBytes()) + packed);
    }
    else if(packing.method == NFirmwareParts::NMethod::CRC)
    {
        NByteBuilder sum;
        sum.AddLe(NCrc32::Update(0, reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size())));
        section = WriteGuided(NFirmwareParts::FromText(packing.guid), HAS_SUM, QByteArray(sum.GetBytes()), packed);
    }
    else
    {
        section = WriteGuided(NFirmwareParts::FromText(packing.guid), NEEDS_WORK, {}, packed);
    }
    return section;
}

QByteArray NFirmwareBuilder::WrapImage(const QByteArray& image, const NFirmwareParts::NPacking& packing) const
{
    // The data of the image starts at a multiple of 16.
    const QByteArray pad = WriteSection(NSectionKind::RAW, QByteArray(VOLUME_ALIGNMENT - SECTION_HEADER * 2, '\0'));
    NFile file;
    file.guid = NFirmwareParts::FromText(PACKED_FILE);
    file.type = NFirmwareParts::VOLUME_FILE;
    file.body = Pack(packing, pad + WriteSection(NSectionKind::VOLUME, image));
    const QByteArray volume = MakeVolume(NRow(), { file });
    return volume;
}

}
