#include "NOfficeFiles.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NExcelWorkbook.h"
#include "NGamePack.h"
#include "NHwpDocument.h"
#include "NNameDecoder.h"
#include "NPowerPointShow.h"
#include "NProgramFile.h"
#include "NVbaProject.h"
#include "NWordDocument.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 8;

// Keeps an error of one part, so that the rest can be shown.
void TryPart(NPackedReader& reader, bool isWhole, const std::function<void()>& add)
{
    try
    {
        add();
    }
    catch(const NArchiveError& error)
    {
        const NArchiveErrorKind kind = error.GetKind();
        const bool isAboutPassword = kind == NArchiveErrorKind::ENCRYPTED || kind == NArchiveErrorKind::WRONG_PASSWORD;
        if(kind == NArchiveErrorKind::READ_FAILED || kind == NArchiveErrorKind::CANCELED || (isWhole && isAboutPassword))
        {
            throw;
        }
        reader.SetListError(error);
    }
}

// Newer documents inside of others are zip files, whose folders tell the program.
[[nodiscard]] QString GuessSuffix(const NFileReader& file)
{
    constexpr size_t HEAD_SIZE = 64 * 1024;
    QString suffix = NProgramFile::GuessSuffix(file, { 0, file.GetSize() });
    if(suffix == QLatin1StringView("zip"))
    {
        const QByteArray head = file.Peek(0, HEAD_SIZE);
        suffix = head.contains("word/") ? QStringLiteral("docx") : head.contains("xl/") ? QStringLiteral("xlsx")
                                                               : head.contains("ppt/")  ? QStringLiteral("pptx")
                                                                                        : suffix;
    }
    return suffix;
}

}

void NOfficeFiles::AddStreams(NPackedReader& reader, const NCompoundStreams& streams, const QString& folder, int depth)
{
    for(const QString& path : streams.keys())
    {
        TryPart(reader, depth == 0 && !path.contains(QLatin1Char('/')), [&]
                {
                    AddStream(reader, streams, path, folder, depth);
                });
    }
}

void NOfficeFiles::AddStream(NPackedReader& reader, const NCompoundStreams& streams, const QString& path, const QString& folder, int depth)
{
    const NFileReaderPtr stream = streams.value(path);
    const QString name = path.section(QLatin1Char('/'), -1);
    const QString source = path.chopped(name.size());
    static const QString NEW_SHOW = QStringLiteral("PP97_DUALSTORAGE/");
    // Where the files of a document go that is in the folder source
    const auto getTarget = [&folder](const QString& source)
    {
        const QString target = source.isEmpty() || source == NEW_SHOW ? folder : folder + QStringLiteral("attachments/") + source.section(QLatin1Char('/'), -2, -2) + QLatin1Char('/');
        return target;
    };
    if(name == QLatin1StringView("WordDocument"))
    {
        NWordDocument(streams, source).AddFiles(reader, getTarget(source));
    }
    else if(name.compare(QLatin1StringView("Workbook"), Qt::CaseInsensitive) == 0 || (name.compare(QLatin1StringView("Book"), Qt::CaseInsensitive) == 0 && !streams.contains(source + QStringLiteral("Workbook"))))
    {
        NExcelWorkbook::AddFiles(reader, stream, getTarget(source));
    }
    // Files for PowerPoint 95 and 97 at once have the newer document in a folder.
    else if(name == QLatin1StringView("PowerPoint Document") && (!source.isEmpty() || !streams.contains(NEW_SHOW + name)))
    {
        const NPowerPointShow show(streams, source);
        show.AddFiles(reader, getTarget(source));
        int number = 0;
        for(const NPowerPointShow::NObject& object : show.GetObjects())
        {
            number += object.isMacros ? 0 : 1;
            const QString target = object.isMacros ? getTarget(source) : getTarget(source) + QStringLiteral("attachments/object-%1/").arg(number);
            TryPart(reader, false, [&]
                    {
                        AddCompound(reader, NDocumentFiles::Wrap(stream, NPowerPointShow::Unpack(object)), target, depth + 1);
                    });
        }
    }
    else if(name == QLatin1StringView("FileHeader") && NHwpDocument::IsMatch(*stream))
    {
        const NHwpDocument document(streams, source);
        document.AddFiles(reader, getTarget(source));
        for(const auto& [objectName, object] : document.GetObjects().asKeyValueRange())
        {
            TryPart(reader, false, [&]
                    {
                        AddCompound(reader, object, getTarget(source) + QStringLiteral("attachments/") + objectName + QLatin1Char('/'), depth + 1);
                    });
        }
    }
    else if(path == QLatin1StringView("VBA/dir") || path.endsWith(QLatin1StringView("/VBA/dir")))
    {
        QString document = source.chopped(4);
        for(const QLatin1StringView project : { QLatin1StringView("Macros/"), QLatin1StringView("_VBA_PROJECT_CUR/") })
        {
            document.chop(document.endsWith(project) ? project.size() : 0);
        }
        NVbaProject::AddMacros(reader, streams, source, getTarget(document) + QStringLiteral("macros/"));
    }
    else if(name == QLatin1StringView("[1]Ole10Native"))
    {
        const QByteArray data = NDocumentFiles::Read(*stream);
        AddAttachment(reader, data.sliced(std::min<qsizetype>(sizeof(quint32), data.size())), source.isEmpty() ? folder : folder + QStringLiteral("attachments/"), source.section(QLatin1Char('/'), -2, -2));
    }
    else if(name == QLatin1StringView("Package") || name == QLatin1StringView("CONTENTS") || name == QLatin1StringView("EmbeddedOdf"))
    {
        const QString suffix = GuessSuffix(*stream);
        if(suffix != QLatin1StringView("bin"))
        {
            const QString number = source.isEmpty() ? QStringLiteral("object") : source.section(QLatin1Char('/'), -2, -2);
            NGamePack::AddStored(reader, stream, (source.isEmpty() ? folder : folder + QStringLiteral("attachments/")) + number + QLatin1Char('.') + suffix, { 0, stream->GetSize() });
        }
    }
}

void NOfficeFiles::AddCompound(NPackedReader& reader, const NFileReaderPtr& file, const QString& folder, int depth)
{
    if(depth > MAX_DEPTH || !NCompoundParser::IsMatch(*file))
    {
        ThrowDamaged();
    }
    NCompoundParser parser(file);
    const NArchiveReaderPtr stored = parser.Parse();
    const qsizetype count = reader.GetEntries().size();
    AddStreams(reader, parser.GetStreams(), folder, depth);
    if(reader.GetEntries().size() == count && !folder.isEmpty())
    {
        // An object of another program. Keep it as it is.
        NGamePack::AddStored(reader, file, folder.chopped(1) + QStringLiteral(".ole"), { 0, file->GetSize() });
    }
}

void NOfficeFiles::AddAttachment(NPackedReader& reader, const QByteArray& data, const QString& folder, const QString& number)
{
    constexpr quint16 PACKAGE = 2;
    QByteArray content = data;
    QString name;
    try
    {
        NByteParser parser(data);
        if(parser.ReadLe16() == PACKAGE)
        {
            const QByteArray label = parser.ReadCString();
            const QByteArray file = parser.ReadCString();
            parser.Skip(sizeof(quint32));
            parser.Skip(parser.ReadLe32()); // where the program kept the file for a while
            const QByteArray inside = parser.ReadBytes(parser.ReadLe32());
            name = NGamePack::CleanPath(file.isEmpty() ? label : file).section(QLatin1Char('/'), -1);
            content = inside;
        }
    }
    catch(const NArchiveError&)
    {
        name.clear(); // Other programs put their own data there.
    }
    if(name.isEmpty())
    {
        name = (number.isEmpty() ? QStringLiteral("object") : number) + QStringLiteral(".bin");
    }
    NGamePack::AddText(reader, folder + name, content);
}

void NOfficeFiles::AddPackageMacros(NPackedReader& reader, const NFileReaderPtr& file)
{
    static const std::array PATHS{ QStringLiteral("word/vbaProject.bin"), QStringLiteral("xl/vbaProject.bin"), QStringLiteral("ppt/vbaProject.bin") };
    for(qsizetype index = 0; index < reader.GetEntries().size(); index++)
    {
        const NArchiveEntry& entry = reader.GetEntries().at(index);
        if(entry.isEncrypted || std::ranges::find(PATHS, entry.path) == PATHS.end())
        {
            continue;
        }
        TryPart(reader, false, [&]
                {
                    AddCompound(reader, NDocumentFiles::Wrap(file, reader.ReadFile(index, NDocumentFiles::MAX_SIZE)), QString(), 1);
                });
        break;
    }
}

}
