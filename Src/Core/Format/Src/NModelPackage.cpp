#include "NModelPackage.h"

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

}

void NModelPackage::AddMeshes(NPackedReader& reader, const NFileReaderPtr& file)
{
    const QString suffix = file->GetPath().section(QLatin1Char('.'), -1).toLower();
    const bool isPrint = suffix == QLatin1StringView("3mf");
    const bool isUsd = suffix == QLatin1StringView("usdz");
    if(!isPrint && !isUsd && suffix != QLatin1StringView("zae"))
    {
        return;
    }
    try
    {
        if(isPrint)
        {
            AddPrintModel(reader);
            return;
        }
        const std::optional<qsizetype> entry = FindEntry(reader, isUsd ? NUsdFormat().GetSuffixes() : NColladaFormat().GetSuffixes());
        if(entry.has_value())
        {
            const NFileReaderPtr model = NDocumentFiles::Wrap(file, reader.ReadFile(*entry, NDocumentFiles::MAX_SIZE));
            if(isUsd)
            {
                NUsdFormat::Append(reader, model);
            }
            else
            {
                NColladaFormat::Append(reader, model);
            }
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
