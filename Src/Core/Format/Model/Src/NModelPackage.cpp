#include "NModelPackage.h"

#include "NAdditiveFormat.h"
#include "NColladaFormat.h"
#include "NDocumentFiles.h"
#include "NPrintModel.h"
#include "NUsdFormat.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] std::optional<qsizetype> FindEntry(const NPackedReader& reader, const QStringList& suffixes)
{
    const QList<NArchiveEntry>& entries = reader.GetEntries();
    for(qsizetype index = 0; index < entries.size(); index++)
    {
        const QString suffix = entries[index].path.section(QLatin1Char('.'), -1).toLower();
        if(suffixes.contains(suffix))
        {
            return index;
        }
    }
    return std::nullopt;
}

void AddPrintModel(NPackedReader& reader)
{
    // The archive grows while its files are read, so the list is made first.
    QHash<QString, qsizetype> parts;
    const QString MAIN = QStringLiteral("3d/3dmodel.model");
    QString main;
    for(qsizetype index = 0; index < reader.GetEntries().size(); index++)
    {
        const QString path = reader.GetEntries()[index].path.toLower();
        if(path.endsWith(QLatin1StringView(".model")))
        {
            parts.insert(path, index);
            main = main.isEmpty() || path == MAIN ? path : main;
        }
    }
    NModelFiles files(reader);
    const auto readPart = [&reader, &parts](const QString& path)
    {
        const QString name = path.toLower().mid(path.startsWith(QLatin1Char('/')) ? 1 : 0);
        QByteArray data;
        if(parts.contains(name))
        {
            data = reader.ReadFile(parts.value(name), NDocumentFiles::MAX_SIZE);
        }
        return data;
    };
    if(!main.isEmpty())
    {
        NPrintModel(files, readPart).AddMeshes(main);
    }
    files.Finish();
}

void AddScene(NPackedReader& reader, const NFileReaderPtr& file, qsizetype entry)
{
    // The scene can be spread over several files.
    QHash<QString, qsizetype> known;
    for(qsizetype index = 0; index < reader.GetEntries().size(); index++)
    {
        known.insert(reader.GetEntries()[index].path, index);
    }
    const auto open = [&reader, &file, &known](const QString& path)
    {
        NFileReaderPtr part;
        if(known.contains(path))
        {
            part = NDocumentFiles::Wrap(file, reader.ReadFile(known.value(path), NDocumentFiles::MAX_SIZE));
        }
        return part;
    };
    const QString path = reader.GetEntries()[entry].path;
    NUsdFormat::Append(reader, open(path), path, open);
}

}

void NModelPackage::AddMeshes(NPackedReader& reader, const NFileReaderPtr& file)
{
    static const QStringList SUFFIXES{ QStringLiteral("3mf"), QStringLiteral("usdz"), QStringLiteral("zae"), QStringLiteral("kmz"), QStringLiteral("amf") };
    const QString suffix = file->GetPath().section(QLatin1Char('.'), -1).toLower();
    if(!SUFFIXES.contains(suffix))
    {
        return;
    }
    try
    {
        if(suffix == QLatin1StringView("3mf"))
        {
            AddPrintModel(reader);
            return;
        }
        const bool isUsd = suffix == QLatin1StringView("usdz");
        const bool isAdditive = suffix == QLatin1StringView("amf");
        const std::optional<qsizetype> entry = FindEntry(reader, isUsd ? NUsdFormat().GetSuffixes() : isAdditive ? NAdditiveFormat().GetSuffixes()
                                                                                                                 : NColladaFormat().GetSuffixes());
        if(!entry.has_value())
        {
            return;
        }
        if(isUsd)
        {
            AddScene(reader, file, *entry);
            return;
        }
        const NFileReaderPtr model = NDocumentFiles::Wrap(file, reader.ReadFile(*entry, NDocumentFiles::MAX_SIZE));
        if(isAdditive)
        {
            NAdditiveFormat::Append(reader, model);
        }
        else
        {
            NColladaFormat::Append(reader, model);
        }
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() == NArchiveErrorKind::READ_FAILED || error.GetKind() == NArchiveErrorKind::CANCELED)
        {
            throw;
        }
        // The files in the archive can still be read.
    }
}

}
