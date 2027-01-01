#include "NSourceWriter.h"

#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NPackField.h"
#include "NVitaPackage.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView TITLE{ "title" };
constexpr QLatin1StringView AUTHOR{ "author" };
constexpr QLatin1StringView DESCRIPTION{ "description" };
constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView CODE{ "gameCode" };
constexpr QLatin1StringView SOURCE_ENGINE{ "Source engine" };
constexpr QLatin1StringView VITA{ "PS Vita" };
constexpr QLatin1StringView ADDON_INFO{ "addon-info.txt" }; // what our reader makes from the start of a pack

[[nodiscard]] quint32 CopyWithCrc(const NPackItem& file, const NPackInput& input, NByteSink& out)
{
    quint32 crc = 0;
    NWatchSink sink(out, [&crc](std::span<const quint8> data)
                    {
                        crc = NCrc32::Update(crc, data.data(), data.size());
                    });
    input.Copy(file, sink);
    return crc;
}

// The list is sorted by extensions, then by folders. A single space stands for an empty text.
void WriteVpk(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint32 MAGIC = 0x55AA1234;
    constexpr quint32 VERSION = 1;
    constexpr quint16 IN_DIRECTORY = 0x7FFF; // the data is behind the list
    constexpr quint16 ITEM_END = 0xFFFF;
    constexpr quint64 HEADER_SIZE = 12;
    struct NItem
    {
        QByteArray name;
        NPackItem file;
        quint64 crcPos = 0; // in the list
    };
    std::map<QByteArray, std::map<QByteArray, std::vector<NItem>>> suffixes;
    for(const NPackItem& file : job.GetFiles())
    {
        const QByteArray path = NPackField::GetPath(file, '/').toLower();
        const qsizetype nameStart = path.lastIndexOf('/') + 1;
        const qsizetype dot = path.lastIndexOf('.');
        const bool hasSuffix = dot > nameStart && dot + 1 < path.size();
        const QByteArray suffix = hasSuffix ? path.sliced(dot + 1) : QByteArrayLiteral(" ");
        const QByteArray folder = nameStart > 0 ? path.first(nameStart - 1) : QByteArrayLiteral(" ");
        const QByteArray name = hasSuffix ? path.sliced(nameStart, dot - nameStart) : path.sliced(nameStart);
        suffixes[suffix][folder].push_back({ name, file });
    }
    NByteBuilder list;
    const auto addText = [&list](const QByteArray& text)
    {
        list.AddBytes(text);
        list.AddU8(0);
    };
    quint64 offset = 0;
    for(auto& [suffix, folders] : suffixes)
    {
        addText(suffix);
        for(auto& [folder, items] : folders)
        {
            addText(folder);
            for(NItem& item : items)
            {
                addText(item.name);
                item.crcPos = list.GetBytes().size();
                list.AddLe(quint32{ 0 });
                list.AddLe(quint16{ 0 }); // no data in the list
                list.AddLe(IN_DIRECTORY);
                list.AddLe(NPackField::Fit<quint32>(offset));
                list.AddLe(NPackField::Fit<quint32>(item.file.size));
                list.AddLe(ITEM_END);
                offset += item.file.size;
            }
            list.AddU8(0);
        }
        list.AddU8(0);
    }
    list.AddU8(0);
    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddLe(VERSION);
    header.AddLe(NPackField::Fit<quint32>(list.GetBytes().size()));
    out.Write(header.GetBytes());
    out.Write(list.GetBytes());
    for(const auto& [suffix, folders] : suffixes)
    {
        for(const auto& [folder, items] : folders)
        {
            for(const NItem& item : items)
            {
                NByteBuilder crc;
                crc.AddLe(CopyWithCrc(item.file, input, out));
                out.WriteAt(HEADER_SIZE + item.crcPos, crc.GetBytes());
            }
        }
    }
}

// The addons of Garry's Mod
void WriteAddon(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint8 VERSION = 3;
    QString title = job.values.value(TITLE);
    QString author = job.values.value(AUTHOR);
    QString description = job.values.value(DESCRIPTION);
    QList<NPackItem> files = job.GetFiles();
    const auto info = std::ranges::find(files, QString(ADDON_INFO), &NPackItem::path);
    if(info != files.end())
    {
        constexpr quint64 MAX_INFO_SIZE = 1024 * 1024;
        const QString text = QString::fromUtf8(input.Read(*info, MAX_INFO_SIZE));
        title = title.isEmpty() ? text.section(QLatin1Char('\n'), 0, 0) : title;
        author = author.isEmpty() ? text.section(QLatin1Char('\n'), 1, 1) : author;
        description = description.isEmpty() ? text.section(QLatin1Char('\n'), 2, -1, QString::SectionSkipEmpty).trimmed() : description;
        files.erase(info);
    }
    NByteBuilder header;
    const auto addText = [&header](const QString& text)
    {
        header.AddBytes(text.toUtf8());
        header.AddU8(0);
    };
    header.AddBytes(QByteArrayLiteral("GMAD"));
    header.AddU8(VERSION);
    header.AddLe(quint64{ 0 }); // the author's number on Steam
    header.AddLe(static_cast<quint64>(QDateTime::currentSecsSinceEpoch()));
    header.AddU8(0); // needed content
    addText(title.isEmpty() ? QStringLiteral("addon") : title);
    addText(description);
    addText(author.isEmpty() ? QStringLiteral("Author Name") : author);
    header.AddLe(quint32{ 1 }); // the version of the addon
    std::vector<quint64> crcPlaces;
    quint32 number = 0;
    for(const NPackItem& file : files)
    {
        header.AddLe(++number);
        addText(file.path.toLower()); // The game only knows small letters.
        header.AddLe(file.size);
        crcPlaces.push_back(header.GetBytes().size());
        header.AddLe(quint32{ 0 });
    }
    header.AddLe(quint32{ 0 });
    out.Write(header.GetBytes());
    for(size_t index = 0; index < crcPlaces.size(); index++)
    {
        NByteBuilder crc;
        crc.AddLe(CopyWithCrc(files[static_cast<qsizetype>(index)], input, out));
        out.WriteAt(crcPlaces[index], crc.GetBytes());
    }
    out.Write(std::vector<quint8>(sizeof(quint32))); // The checksum of everything can be left out.
}

}

QStringList NSourceWriter::GetSuffixes() const
{
    return { QStringLiteral("vpk"), QStringLiteral("gma") };
}

QList<NPackSlot> NSourceWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places{ { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
    if(suffix == QLatin1StringView("gma"))
    {
        places.push_back({ TITLE, NSlotKind::ONE_TEXT, {}, false, {}, {} });
        places.push_back({ AUTHOR, NSlotKind::ONE_TEXT, {}, false, {}, {} });
        places.push_back({ DESCRIPTION, NSlotKind::ONE_TEXT, {}, false, {}, {} });
    }
    else
    {
        places.push_back({ KIND, NSlotKind::CHOICE, {}, false, { SOURCE_ENGINE, VITA }, SOURCE_ENGINE });
        places.push_back({ TITLE, NSlotKind::ONE_TEXT, {}, false, {}, {} }); // these two are only for the console
        places.push_back({ CODE, NSlotKind::ONE_TEXT, {}, false, {}, {} });
    }
    return places;
}

bool NSourceWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NSourceWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const bool isPack = job.suffix == QLatin1StringView("vpk");
    if(isPack && (job.values.value(KIND) == VITA || NVitaPackage::IsPackage(job.items)))
    {
        NVitaPackage::Write(job, job.values.value(TITLE), job.values.value(CODE), input, out);
    }
    else if(isPack)
    {
        WriteVpk(job, input, out);
    }
    else
    {
        WriteAddon(job, input, out);
    }
}

}
