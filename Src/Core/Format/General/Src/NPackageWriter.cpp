#include "NPackageWriter.h"

#include "NZipWriter.h"

namespace NoAdZip
{

namespace
{

// The first file, which tells what the rest is. Office documents start with the list of their parts.
constexpr QLatin1StringView CONTENT_TYPES{ "[Content_Types].xml" };
constexpr QLatin1StringView MIME_TYPE{ "mimetype" };
constexpr QLatin1StringView MANIFEST{ "META-INF/MANIFEST.MF" };

// The content of the file "mimetype". Empty for other formats
QByteArray GetMimeType(const QString& suffix)
{
    static const QHash<QString, QByteArray> TYPES{
        { QStringLiteral("epub"), "application/epub+zip" },
        { QStringLiteral("odt"), "application/vnd.oasis.opendocument.text" },
        { QStringLiteral("ods"), "application/vnd.oasis.opendocument.spreadsheet" },
        { QStringLiteral("odp"), "application/vnd.oasis.opendocument.presentation" },
        { QStringLiteral("odg"), "application/vnd.oasis.opendocument.graphics" },
        { QStringLiteral("hwpx"), "application/hwp+zip" },
    };
    const QByteArray type = TYPES.value(suffix);
    return type;
}

bool IsJava(const QString& suffix)
{
    const bool isJava = suffix == QLatin1StringView("jar") || suffix == QLatin1StringView("war") || suffix == QLatin1StringView("ear");
    return isJava;
}

// Folders that this app shows in addition to what is in the file
bool IsMade(const QString& path, const QList<NPackItem>& items)
{
    static const QStringList FOLDERS{ QStringLiteral("macros"), QStringLiteral("meshes") };
    const bool isMade = FOLDERS.contains(path.section(QLatin1Char('/'), 0, 0)) && NPackageWriter::IsPackage(items);
    return isMade;
}

}

QStringList NPackageWriter::GetSuffixes() const
{
    const QString names = QStringLiteral("jar war ear apk aar ipa xpi nupkg whl vsix appx msix docx docm dotx dotm xlsx xlsm xlsb xltx xltm xlam pptx pptm potx potm ppsx ppsm odt ods odp odg hwpx epub cbz kmz pk3 pk4 xps zae");
    const QStringList suffixes = names.split(QLatin1Char(' '));
    return suffixes;
}

QList<NPackSlot> NPackageWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NPackageWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

bool NPackageWriter::IsPackage(const QList<NPackItem>& items)
{
    const bool isPackage = std::ranges::any_of(items, [](const NPackItem& item)
                                               {
                                                   return item.path == CONTENT_TYPES;
                                               });
    return isPackage;
}

void NPackageWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    WritePackage(job, input, out);
}

void NPackageWriter::WritePackage(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint16 ANDROID_PADDING = 0xD935;
    constexpr size_t ANDROID_ALIGNMENT = 4;
    NPackJob package = job;
    package.items.clear();
    NZipOptions options;
    options.hasTimes = false;
    options.storedPaths << MIME_TYPE;
    if(job.suffix == QLatin1StringView("apk"))
    {
        // Android maps this file into memory.
        options.storedPaths << QStringLiteral("resources.arsc");
        options.alignment = ANDROID_ALIGNMENT;
        options.paddingId = ANDROID_PADDING;
    }

    // Readers look at the first file, and most of them do not want folders.
    const std::array<QLatin1StringView, 3> firstPaths{ MIME_TYPE, CONTENT_TYPES, MANIFEST };
    std::array<bool, 3> isFound{};
    qsizetype firstCount = 0;
    for(const NPackItem& item : job.items)
    {
        if(item.isDirectory || IsMade(item.path, job.items))
        {
            continue;
        }
        const auto first = std::ranges::find(firstPaths, item.path);
        if(first != firstPaths.end())
        {
            isFound[static_cast<size_t>(first - firstPaths.begin())] = true;
            package.items.insert(firstCount++, item);
        }
        else
        {
            package.items.push_back(item);
        }
    }
    const auto addFirst = [&package](QLatin1StringView path, const QByteArray& data)
    {
        NPackItem item = NPackItem::Make(path, data);
        item.modified = QDateTime::currentDateTime();
        package.items.push_front(item);
    };
    const QByteArray mimeType = GetMimeType(job.suffix);
    if(!mimeType.isEmpty() && !isFound[0])
    {
        addFirst(MIME_TYPE, mimeType);
    }
    if(IsJava(job.suffix) && !isFound[2])
    {
        addFirst(MANIFEST, QByteArrayLiteral("Manifest-Version: 1.0\r\n\r\n"));
    }
    NZipWriter::Write(package, input, out, options);
}

}
