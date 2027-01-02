#include "NVolumeGroup.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDiskMap.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR = 512;
constexpr quint64 LABEL_SECTORS = 4; // one of which has the label
constexpr QByteArrayView LABEL{ "LABELONE" };
constexpr QByteArrayView KIND{ "LVM2 001" };
constexpr quint64 KIND_PLACE = 24;
constexpr quint64 MAX_TEXT = 16 * 1024 * 1024;
constexpr int MAX_DEPTH = 16;

// Where the label of the partition is, if it has one
std::optional<quint64> FindLabel(const NFileReader& file)
{
    const QByteArray sectors = file.Peek(0, LABEL_SECTORS * SECTOR);
    for(qsizetype pos = 0; pos < sectors.size(); pos += SECTOR)
    {
        if(sectors.mid(pos, LABEL.size()) == LABEL && sectors.mid(pos + static_cast<qsizetype>(KIND_PLACE), KIND.size()) == KIND)
        {
            return static_cast<quint64>(pos);
        }
    }
    return std::nullopt;
}

// Reads the text that describes a group: name = value, name = [values], and name { ... }. Numbers become strings.
class NNotesParser final
{
public:
    explicit NNotesParser(const QByteArray& text)
        : text(text)
    {
    }

    [[nodiscard]] QJsonObject Read(const int depth = 0)
    {
        QJsonObject object;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        for(QByteArray name = ReadWord(); !name.isEmpty() && name != "}"; name = ReadWord())
        {
            const QByteArray sign = ReadWord();
            if(sign == "{")
            {
                object.insert(QString::fromUtf8(name), Read(depth + 1));
            }
            else if(sign == "=")
            {
                object.insert(QString::fromUtf8(name), ReadValue());
            }
            else
            {
                ThrowDamaged();
            }
        }
        return object;
    }

private:
    [[nodiscard]] QJsonValue ReadValue()
    {
        QByteArray word = ReadWord();
        if(word != "[")
        {
            return QString::fromUtf8(word);
        }
        QJsonArray values;
        for(word = ReadWord(); !word.isEmpty() && word != "]"; word = ReadWord())
        {
            if(word != ",")
            {
                values.append(QString::fromUtf8(word));
            }
        }
        return values;
    }

    void SkipSpace()
    {
        while(this->pos < this->text.size() && (this->text.at(this->pos) <= ' ' || this->text.at(this->pos) == '#'))
        {
            const qsizetype lineEnd = this->text.indexOf('\n', this->pos);
            this->pos = this->text.at(this->pos) == '#' ? (lineEnd < 0 ? this->text.size() : lineEnd) : this->pos + 1;
        }
    }

    // A sign, a name, a number, or the inside of a string. Nothing at the end
    [[nodiscard]] QByteArray ReadWord()
    {
        constexpr QByteArrayView SIGNS{ "{}[]=," };
        SkipSpace();
        if(this->pos >= this->text.size())
        {
            return {};
        }
        const char first = this->text.at(this->pos);
        QByteArray word(1, first);
        this->pos++;
        if(SIGNS.contains(first))
        {
            return word;
        }
        if(first == '"')
        {
            word.clear();
            while(this->pos < this->text.size() && this->text.at(this->pos) != '"')
            {
                this->pos += this->text.at(this->pos) == '\\' && this->pos + 1 < this->text.size() ? 1 : 0;
                word += this->text.at(this->pos);
                this->pos++;
            }
            this->pos++;
            return word.isEmpty() ? QByteArrayLiteral(" ") : word; // not the end
        }
        while(this->pos < this->text.size() && this->text.at(this->pos) > ' ' && !SIGNS.contains(this->text.at(this->pos)))
        {
            word += this->text.at(this->pos);
            this->pos++;
        }
        return word;
    }

    const QByteArray& text;
    qsizetype pos = 0;
};

struct NMember
{
    QString id; // without the hyphens of the text
    NFileReaderPtr file;
};

// The newest text that describes the group. It lies in a ring.
QByteArray ReadNotes(const NFileReader& file, const quint64 area, const quint64 areaSize)
{
    constexpr QByteArrayView MAGIC{ " LVM2 x[5A%r0N*>" };
    constexpr quint64 HEAD_SIZE = SECTOR;
    constexpr quint64 PLACES = 40;
    NByteParser head(file.ReadBlock(area, HEAD_SIZE));
    head.Skip(sizeof(quint32));
    if(head.ReadBytes(static_cast<quint64>(MAGIC.size())) != MAGIC)
    {
        return {};
    }
    head.Seek(PLACES);
    const quint64 offset = head.ReadLe64();
    const quint64 size = head.ReadLe64();
    if(size == 0)
    {
        return {};
    }
    if(size > MAX_TEXT || areaSize <= HEAD_SIZE || offset < HEAD_SIZE || offset >= areaSize || size > areaSize - HEAD_SIZE)
    {
        ThrowDamaged();
    }
    const quint64 first = std::min(size, areaSize - offset);
    QByteArray text = file.ReadBlock(area + offset, first);
    if(size > first)
    {
        text += file.ReadBlock(area + HEAD_SIZE, size - first);
    }
    return text;
}

// Adds the member, and returns the text, which not every member has.
QByteArray ReadMember(const NFileReaderPtr& file, std::vector<NMember>& members)
{
    constexpr quint64 ID_SIZE = 32;
    constexpr quint64 OFFSET_PLACE = 20;
    const std::optional<quint64> label = FindLabel(*file);
    if(!label)
    {
        return {};
    }
    NByteParser parser(file->ReadBlock(*label, SECTOR));
    parser.Seek(OFFSET_PLACE);
    parser.Seek(parser.ReadLe32());
    members.push_back({ QString::fromLatin1(parser.ReadBytes(ID_SIZE)), file });
    parser.Skip(sizeof(quint64));
    while(parser.ReadLe64() != 0) // where the data is, which the text says too
    {
        parser.Skip(sizeof(quint64));
    }
    parser.Skip(sizeof(quint64));
    QByteArray text;
    for(quint64 area = parser.ReadLe64(); area != 0 && text.isEmpty(); area = parser.ReadLe64())
    {
        text = ReadNotes(*file, area, parser.ReadLe64());
    }
    return text;
}

quint64 GetNumber(const QJsonObject& object, const char* name)
{
    return object.value(QLatin1StringView(name)).toString().toULongLong();
}

QJsonObject GetObject(const QJsonObject& object, const char* name)
{
    return object.value(QLatin1StringView(name)).toObject();
}

class NGroup final
{
public:
    NGroup(QJsonObject notes, const std::vector<NMember>& members)
        : notes(std::move(notes))
        , extentSize(GetNumber(this->notes, "extent_size") * SECTOR)
        , volumes(GetObject(this->notes, "logical_volumes"))
    {
        constexpr quint64 MAX_EXTENT = 64ULL << 30;
        if(this->extentSize == 0 || this->extentSize > MAX_EXTENT)
        {
            ThrowDamaged();
        }
        const QJsonObject places = GetObject(this->notes, "physical_volumes");
        for(auto place = places.constBegin(); place != places.constEnd(); ++place)
        {
            const QString id = place->toObject().value(QStringLiteral("id")).toString().remove(QLatin1Char('-'));
            const auto found = std::ranges::find(members, id, &NMember::id);
            if(found != members.end())
            {
                this->disks.insert(place.key(), { found->file, GetNumber(place->toObject(), "pe_start") * SECTOR });
            }
        }
    }

    [[nodiscard]] std::vector<NDiskVolumes::NNamedVolume> Open() const
    {
        std::vector<NDiskVolumes::NNamedVolume> result;
        for(auto volume = this->volumes.constBegin(); volume != this->volumes.constEnd(); ++volume)
        {
            if(!volume->toObject().value(QStringLiteral("status")).toArray().contains(QStringLiteral("VISIBLE")))
            {
                continue; // a part of another one
            }
            NDiskVolumes::NNamedVolume named;
            named.name = volume.key();
            try
            {
                named.data = OpenVolume(volume.key(), 0);
            }
            catch(const NArchiveError& error)
            {
                named.problem = error;
            }
            result.push_back(std::move(named));
        }
        return result;
    }

private:
    struct NDisk
    {
        NFileReaderPtr file;
        quint64 start = 0; // of the first extent
    };

    [[nodiscard]] NFileReaderPtr OpenVolume(const QString& name, const int depth) const
    {
        const QJsonObject volume = GetObject(this->volumes, name.toUtf8().constData());
        const quint64 count = GetNumber(volume, "segment_count");
        constexpr quint64 MAX_COUNT = 1'000'000;
        if(depth > MAX_DEPTH || count == 0 || count > MAX_COUNT)
        {
            ThrowDamaged();
        }
        quint64 extents = 0;
        for(quint64 index = 1; index <= count; index++)
        {
            extents += GetNumber(GetObject(volume, ("segment" + QByteArray::number(index)).constData()), "extent_count");
        }
        if(extents > std::numeric_limits<qint64>::max() / this->extentSize)
        {
            ThrowDamaged();
        }
        NDiskMap map(this->disks.isEmpty() ? nullptr : this->disks.cbegin()->file, extents * this->extentSize);
        for(quint64 index = 1; index <= count; index++)
        {
            AddSegment(map, GetObject(volume, ("segment" + QByteArray::number(index)).constData()), depth);
        }
        NFileReaderPtr disk = map.MakeDisk();
        return disk;
    }

    void AddSegment(NDiskMap& map, const QJsonObject& segment, const int depth) const
    {
        const QString kind = segment.value(QStringLiteral("type")).toString();
        const quint64 size = GetNumber(segment, "extent_count") * this->extentSize;
        if(kind == QStringLiteral("striped") || kind == QStringLiteral("linear"))
        {
            AddStripes(map, segment, size);
        }
        else if(kind == QStringLiteral("zero") || kind == QStringLiteral("error"))
        {
            map.AddFill(size);
        }
        else if(kind == QStringLiteral("mirror") || kind == QStringLiteral("raid1"))
        {
            // Every copy is complete. The list of raid1 has a second volume for each, with its notes.
            const bool isRaid = kind == QStringLiteral("raid1");
            const QJsonArray copies = segment.value(isRaid ? QStringLiteral("raids") : QStringLiteral("mirrors")).toArray();
            const NFileReaderPtr copy = OpenVolume(copies.at(isRaid ? 1 : 0).toString(), depth + 1);
            map.AddOther(copy, GetNumber(segment, "start_extent") * this->extentSize, size);
        }
        else
        {
            ThrowUnsupported(QStringLiteral("LVM %1").arg(kind));
        }
    }

    void AddStripes(NDiskMap& map, const QJsonObject& segment, const quint64 size) const
    {
        const QJsonArray stripes = segment.value(QStringLiteral("stripes")).toArray();
        const quint64 count = static_cast<quint64>(stripes.size()) / 2;
        const quint64 piece = count > 1 ? GetNumber(segment, "stripe_size") * SECTOR : size;
        if(count == 0 || piece == 0)
        {
            ThrowDamaged();
        }
        for(quint64 pos = 0; pos < size; pos += piece)
        {
            const quint64 number = pos / piece;
            const qsizetype place = static_cast<qsizetype>(number % count) * 2;
            const auto disk = this->disks.constFind(stripes.at(place).toString());
            if(disk == this->disks.constEnd())
            {
                throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, stripes.at(place).toString());
            }
            const quint64 first = stripes.at(place + 1).toString().toULongLong();
            if(first > disk->file->GetSize() / this->extentSize)
            {
                ThrowDamaged();
            }
            map.AddOther(disk->file, disk->start + first * this->extentSize + number / count * piece, std::min(piece, size - pos));
        }
    }

    QJsonObject notes;
    quint64 extentSize;
    QJsonObject volumes;
    QHash<QString, NDisk> disks;
};

}

bool NVolumeGroup::IsMember(const NFileReader& file)
{
    const bool isMember = FindLabel(file).has_value();
    return isMember;
}

std::vector<NDiskVolumes::NNamedVolume> NVolumeGroup::Open(const std::vector<NFileReaderPtr>& members)
{
    std::vector<NMember> known;
    QList<QByteArray> texts;
    for(const NFileReaderPtr& member : members)
    {
        texts.push_back(ReadMember(member, known));
    }
    std::vector<NDiskVolumes::NNamedVolume> volumes;
    QSet<QString> seen; // Every member has the text of its group.
    for(const QByteArray& text : texts)
    {
        const QJsonObject groups = NNotesParser(text).Read();
        for(const QJsonValue& item : groups)
        {
            const QString id = item.toObject().value(QStringLiteral("id")).toString();
            if(!item.isObject() || id.isEmpty() || seen.contains(id))
            {
                continue;
            }
            seen.insert(id);
            std::vector<NDiskVolumes::NNamedVolume> found = NGroup(item.toObject(), known).Open();
            std::ranges::move(found, std::back_inserter(volumes));
        }
    }
    return volumes;
}

}
