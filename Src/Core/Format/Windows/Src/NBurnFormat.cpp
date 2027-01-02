#include "NBurnFormat.h"

#include <QHash>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NCabFormat.h"
#include "NGamePack.h"
#include "NNestedReader.h"
#include "NPackedReader.h"
#include "NPeParser.h"
#include "NUniquePaths.h"
#include "NXmlElement.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x00F14300;

std::optional<NExtent> FindList(const NFileReader& file)
{
    constexpr quint64 MIN_SIZE = 48;
    std::optional<NExtent> list;
    if(file.Peek(0, 2) == "MZ")
    {
        const NPeParser program(file);
        for(const NPeSection& section : program.GetSections())
        {
            if(section.name == QLatin1StringView(".wixburn") && section.data.size >= MIN_SIZE)
            {
                list = section.data;
            }
        }
    }
    return list;
}

// In the cabinets, the files only have numbers. A list in XML says what they are called.
void AddNames(const NXmlElement& element, QHash<QString, QString>& names)
{
    for(const NXmlElement& child : element.children)
    {
        const QString source = child.GetAttribute(QLatin1StringView("SourcePath"));
        const QString path = child.GetAttribute(QLatin1StringView("FilePath"));
        if(!source.isEmpty() && !path.isEmpty())
        {
            names.insert(source, path);
        }
        AddNames(child, names);
    }
}

}

QStringList NBurnFormat::GetSuffixes() const
{
    return { QStringLiteral("exe") };
}

bool NBurnFormat::IsMatch(const NFileReader& file) const
{
    const std::optional<NExtent> list = FindList(file);
    const bool isMatch = list && NByteParser(file.ReadBlock(list->offset, sizeof(quint32))).ReadLe32() == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NBurnFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 ID_SIZE = 16;
    constexpr quint32 MAX_COUNT = 64;
    constexpr quint64 MAX_LIST = 64 * 1024 * 1024;
    const std::optional<NExtent> place = FindList(*file);
    if(!place)
    {
        ThrowDamaged();
    }
    NByteParser list(file->ReadBlock(place->offset, place->size));
    list.Skip(sizeof(quint32) + sizeof(quint32) + ID_SIZE); // mark, version, number of the bundle
    const quint64 stubSize = list.ReadLe32();
    list.Skip(sizeof(quint32)); // checksum
    const quint64 signaturePos = list.ReadLe32();
    const quint64 signatureSize = list.ReadLe32();
    list.Skip(sizeof(quint32)); // kind of the containers, always a cabinet
    const quint32 count = std::min(list.ReadLe32(), MAX_COUNT);
    std::vector<NExtent> cabinets;
    quint64 next = stubSize;
    for(quint32 index = 0; index < count; index++)
    {
        const quint64 size = list.ReadLe32();
        cabinets.push_back({ next, size });
        next += size;
        // The signature was added before the other containers.
        next = index == 0 && signaturePos > 0 ? signaturePos + signatureSize : next;
    }

    QHash<QString, QString> names;
    auto paths = std::make_shared<NUniquePaths>();
    auto result = std::make_unique<NNestedReader>();
    const NCabFormat cabinet;
    for(size_t index = 0; index < cabinets.size(); index++)
    {
        const NExtent& data = cabinets[index];
        if(data.size == 0)
        {
            continue;
        }
        if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME); // a setup that loads the rest from the internet
        }
        const auto view = std::make_shared<NFileReader>(file, std::vector<NExtent>{ data });
        NArchiveReaderPtr reader = cabinet.Open(view);
        if(index == 0)
        {
            const auto* const packed = dynamic_cast<const NPackedReader*>(reader.get());
            const QList<NArchiveEntry>& entries = reader->GetEntries();
            for(qsizetype entry = 0; packed != nullptr && entry < entries.size(); entry++)
            {
                if(entries[entry].path == QStringLiteral("0"))
                {
                    names.insert(QStringLiteral("0"), QStringLiteral("manifest.xml"));
                    AddNames(NXmlElement::ReadTree(packed->ReadFile(entry, MAX_LIST)), names);
                }
            }
        }
        const QString folder = index == 0 ? QStringLiteral("setup/") : QString(); // the window of the setup program itself
        result->Add(std::move(reader), [&names, &paths, &folder](const QString& path)
                    {
                        const QString full = paths->Make(NGamePack::CleanPath(folder + names.value(path, path)));
                        return full;
                    });
    }
    return result;
}

}
