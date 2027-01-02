#include "NGameMakerFormat.h"

#include <QFileInfo>
#include <QtEndian>

#include "NGameMakerImage.h"
#include "NGamePack.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEADER_SIZE = 8;
constexpr QByteArrayView MAGIC{ "FORM" };

// Parts with a name of four letters. Most of them start with a list of places in the file.
class NGameMakerParts final
{
public:
    explicit NGameMakerParts(const NFileReader& file)
    {
        quint64 position = PART_HEADER_SIZE;
        while(file.GetSize() - position >= PART_HEADER_SIZE)
        {
            constexpr size_t MAX_PARTS = 1000;
            NByteParser header(file.ReadBlock(position, PART_HEADER_SIZE));
            const QByteArray name = header.ReadBytes(4);
            const quint64 size = header.ReadLe32();
            position += PART_HEADER_SIZE;
            if(size > file.GetSize() - position || this->parts.size() >= MAX_PARTS)
            {
                ThrowDamaged();
            }
            this->parts.emplace_back(name, NExtent{ position, size });
            position += size;
        }
    }

    [[nodiscard]] const std::vector<std::pair<QByteArray, NExtent>>& GetAll() const
    {
        return this->parts;
    }

    [[nodiscard]] NExtent Find(QByteArrayView name) const
    {
        const auto found = std::ranges::find(this->parts, name, &std::pair<QByteArray, NExtent>::first);
        return found == this->parts.end() ? NExtent{} : found->second;
    }

    [[nodiscard]] static std::vector<quint64> ReadPlaces(const NFileReader& file, const NExtent& part)
    {
        std::vector<quint64> places;
        if(part.size >= sizeof(quint32))
        {
            const quint32 count = qFromLittleEndian<quint32>(file.ReadBlock(part.offset, sizeof(quint32)).constData());
            NGamePack::CheckCount(count, sizeof(quint32), part.size - sizeof(quint32));
            NByteParser list(file.ReadBlock(part.offset + sizeof(quint32), count * sizeof(quint32)));
            for(quint32 index = 0; index < count; index++)
            {
                places.push_back(list.ReadLe32());
            }
        }
        return places;
    }

private:
    std::vector<std::pair<QByteArray, NExtent>> parts;
};

// The size comes before the text.
[[nodiscard]] QByteArray ReadText(const NFileReader& file, quint64 place)
{
    constexpr quint32 MAX_SIZE = 1024 * 1024;
    const quint32 size = place < sizeof(quint32) ? 0 : qFromLittleEndian<quint32>(file.ReadBlock(place - sizeof(quint32), sizeof(quint32)).constData());
    if(size > MAX_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray text = file.ReadBlock(place, size);
    return text;
}

// The names of the sounds that are in one file, by their places in it. group: 0 for the main file
[[nodiscard]] std::map<quint32, QString> ReadSoundNames(const NFileReader& file, const NGameMakerParts& parts, quint32 group)
{
    constexpr quint64 ITEM_SIZE = 36;
    constexpr quint64 GROUP_START = 28;
    std::map<quint32, QString> names;
    const NExtent part = parts.Find("SOND");
    for(const quint64 place : NGameMakerParts::ReadPlaces(file, part))
    {
        NByteParser item(file.ReadBlock(place, ITEM_SIZE));
        const quint32 name = item.ReadLe32();
        item.Seek(GROUP_START);
        const quint32 itemGroup = item.ReadLe32();
        const quint32 number = item.ReadLe32();
        if(itemGroup == group)
        {
            names.emplace(number, NGamePack::CleanPath(ReadText(file, name)));
        }
    }
    return names;
}

class NGameMakerParser final
{
public:
    explicit NGameMakerParser(NFileReaderPtr file)
        : file(std::move(file))
        , parts(*this->file)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        for(const auto& [name, place] : this->parts.GetAll())
        {
            if(name == "TXTR")
            {
                AddPictures(place);
            }
            else if(name == "AUDO")
            {
                AddSounds(place);
            }
            else
            {
                NGamePack::AddStored(*this->reader, this->file, QStringLiteral("Data/%1.bin").arg(NGamePack::CleanPath(name.trimmed())), place);
            }
        }
        AddTexts();
        return std::move(this->reader);
    }

private:
    // The items have more fields in newer versions. The last one is always where the picture is.
    void AddPictures(const NExtent& part)
    {
        constexpr quint64 MAX_ITEM_SIZE = 64;
        const std::vector<quint64> items = NGameMakerParts::ReadPlaces(*this->file, part);
        if(items.empty())
        {
            return;
        }
        const quint64 end = part.offset + part.size;
        quint64 itemSize = 0;
        for(size_t index = 0; index + 1 < items.size() && itemSize == 0; index++)
        {
            itemSize = items[index + 1] > items[index] ? items[index + 1] - items[index] : 0;
        }
        // With only one picture, its place is the first number that leads to one.
        const auto isPicture = [this, &part, end](quint64 place)
        {
            constexpr size_t HEAD_SIZE = 4;
            const QByteArray head = place >= part.offset && place < end ? this->file->Peek(place, HEAD_SIZE) : QByteArray();
            return NGameMakerImage::IsPng(head) || head == "2zoq" || head == "fioq";
        };
        std::vector<quint64> places;
        for(const quint64 item : items)
        {
            NByteParser fields(this->file->ReadBlock(item, std::min(itemSize == 0 ? MAX_ITEM_SIZE : std::min(itemSize, MAX_ITEM_SIZE), end - std::min(item, end))));
            quint64 place = 0;
            while(fields.GetLeft() >= sizeof(quint32) && place == 0)
            {
                const quint32 number = fields.ReadLe32();
                place = isPicture(number) ? number : 0;
            }
            places.push_back(place); // 0: in a file of its own
        }
        for(size_t index = 0; index < places.size(); index++)
        {
            if(places[index] == 0)
            {
                continue;
            }
            const auto next = std::ranges::find_if(places.begin() + static_cast<qptrdiff>(index) + 1, places.end(), [](quint64 place)
                                                   {
                                                       return place != 0;
                                                   });
            const quint64 pictureEnd = next != places.end() && *next > places[index] ? *next : end;
            const NExtent data{ places[index], pictureEnd - places[index] };
            const QString path = QStringLiteral("Textures/%1.png").arg(index);
            if(NGameMakerImage::IsPng(this->file->Peek(data.offset, 4)))
            {
                NGamePack::AddStored(*this->reader, this->file, path, data);
                continue;
            }
            NGamePack::AddMade(*this->reader, path, NArchiveEntry::UNKNOWN_SIZE, [file = this->file, data]
                               {
                                   QByteArray png = NGameMakerImage::ToPng(file, data);
                                   return png;
                               });
        }
    }

    void AddSounds(const NExtent& part)
    {
        constexpr size_t HEAD_SIZE = 16;
        const std::map<quint32, QString> names = FindSoundNames();
        const std::vector<quint64> places = NGameMakerParts::ReadPlaces(*this->file, part);
        for(size_t index = 0; index < places.size(); index++)
        {
            const quint64 size = qFromLittleEndian<quint32>(this->file->ReadBlock(places[index], sizeof(quint32)).constData());
            const NExtent data{ places[index] + sizeof(quint32), size };
            const auto name = names.find(static_cast<quint32>(index));
            QString path = QStringLiteral("Sounds/%1").arg(index, 4, 10, QLatin1Char('0'));
            path += name == names.end() ? QString() : QLatin1Char(' ') + name->second;
            NGamePack::AddStored(*this->reader, this->file, path + QLatin1Char('.') + NProgramFile::GuessSuffix(this->file->Peek(data.offset, HEAD_SIZE)), data);
        }
    }

    // The names for the other sound files are in the main one.
    [[nodiscard]] std::map<quint32, QString> FindSoundNames() const
    {
        static constexpr QLatin1StringView GROUP_FILE{ "audiogroup" };
        std::map<quint32, QString> names;
        if(this->parts.Find("SOND").size > 0)
        {
            names = ReadSoundNames(*this->file, this->parts, 0);
            return names;
        }
        const QString name = QFileInfo(this->file->GetPath()).completeBaseName();
        bool isNumber = false;
        const quint32 group = name.startsWith(GROUP_FILE) ? name.sliced(GROUP_FILE.size()).toUInt(&isNumber) : 0;
        if(!isNumber)
        {
            return names;
        }
        for(const QLatin1StringView mainName : { QLatin1StringView("data.win"), QLatin1StringView("game.unx"), QLatin1StringView("game.ios"), QLatin1StringView("game.droid") })
        {
            const QString path = NGamePack::GetNeighbor(*this->file, mainName);
            if(QFileInfo(path).isFile())
            {
                try
                {
                    const NFileReader mainFile(path);
                    names = ReadSoundNames(mainFile, NGameMakerParts(mainFile), group);
                }
                catch(const NArchiveError&)
                {
                    names.clear(); // The sounds can be read without their names.
                }
                break;
            }
        }
        return names;
    }

    // One text in each line
    void AddTexts()
    {
        const NExtent part = this->parts.Find("STRG");
        if(part.size == 0)
        {
            return;
        }
        NGamePack::AddMade(*this->reader, QStringLiteral("strings.txt"), NArchiveEntry::UNKNOWN_SIZE, [file = this->file, part]
                           {
                               const QByteArray data = file->ReadBlock(part.offset, part.size);
                               QByteArray texts;
                               for(const quint64 place : NGameMakerParts::ReadPlaces(*file, part))
                               {
                                   NByteParser text(data);
                                   text.Seek(place - std::min(place, part.offset));
                                   texts += text.ReadBytes(text.ReadLe32()).replace("\n", "\\n") + '\n';
                               }
                               return texts;
                           });
    }

    NFileReaderPtr file;
    NGameMakerParts parts;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NGameMakerFormat::GetSuffixes() const
{
    return { QStringLiteral("win"), QStringLiteral("unx"), QStringLiteral("dat") };
}

bool NGameMakerFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, PART_HEADER_SIZE + 4);
    const bool isMatch = head.startsWith(MAGIC) && (head.endsWith("GEN8") || head.endsWith("AUDO")) && qFromLittleEndian<quint32>(head.constData() + 4) + PART_HEADER_SIZE <= file.GetSize();
    return isMatch;
}

NArchiveReaderPtr NGameMakerFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NGameMakerParser(file).Parse();
    return reader;
}

}
