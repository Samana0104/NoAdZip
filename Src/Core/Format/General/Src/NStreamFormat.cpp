#include "NStreamFormat.h"

#include <QFileInfo>

#include "NAheadSource.h"
#include "NAppleArchiveParser.h"
#include "NCpioParser.h"
#include "NFileSource.h"
#include "NGzipDecoder.h"
#include "NLzopDecoder.h"
#include "NNameDecoder.h"
#include "NStreamPacker.h"
#include "NStreamSplitter.h"
#include "NTarParser.h"

namespace NoAdZip
{

namespace
{

NPackerKind DetectFile(const NFileReader& file)
{
    NPackerKind kind = NStreamPacker::Detect(file.Peek(0, NStreamPacker::MAGIC_SIZE));
    const QString path = file.GetPath().toLower();
    if(kind == NPackerKind::NONE && (path.endsWith(QLatin1StringView(".br")) || path.endsWith(QLatin1StringView(".tbr"))))
    {
        kind = NPackerKind::BROTLI;
    }
    return kind;
}

void UseHeader(NArchiveEntry& entry, const QByteArray& fileName, const QDateTime& modified)
{
    const QString name = NNameDecoder::Decode(fileName).section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
    if(!name.isEmpty() && name != QLatin1StringView("..") && name != QLatin1StringView("."))
    {
        entry.path = name;
    }
    if(modified.isValid())
    {
        entry.modified = modified;
    }
}

// The file inside has the name of the packed file without the last extension.
NArchiveEntry MakeEntry(const NFileReaderPtr& file, NPackerKind kind)
{
    const QFileInfo info(file->GetPath());
    NArchiveEntry entry;
    entry.path = info.completeBaseName();
    entry.size = NArchiveEntry::UNKNOWN_SIZE;
    entry.modified = info.lastModified();
    if(kind == NPackerKind::GZIP)
    {
        NInputBuffer input(std::make_unique<NFileSource>(file, 0, file->GetSize()));
        const NGzipHeader header = NGzipDecoder::ReadHeader(input);
        UseHeader(entry, header.fileName, header.modified);
    }
    else if(kind == NPackerKind::LZOP)
    {
        NInputBuffer input(std::make_unique<NFileSource>(file, 0, file->GetSize()));
        const NLzopHeader header = NLzopDecoder::ReadHeader(input);
        UseHeader(entry, header.fileName, header.modified);
    }
    if(entry.path.isEmpty())
    {
        entry.path = info.fileName();
    }
    return entry;
}

}

QStringList NStreamFormat::GetSuffixes() const
{
    const QString names = QStringLiteral("gz tgz bz2 tbz2 tbz xz txz lzma tlz lz zst tzst lz4 z taz lzo tzo br tbr lzfse sz pbzx aar yaa");
    const QStringList suffixes = names.split(QLatin1Char(' '));
    return suffixes;
}

bool NStreamFormat::IsMatch(const NFileReader& file) const
{
    return DetectFile(file) != NPackerKind::NONE;
}

NArchiveReaderPtr NStreamFormat::Open(const NFileReaderPtr& file) const
{
    const NPackerKind kind = DetectFile(*file);
    const NPackedReader::NOpenStream open = [file, kind]
    {
        NSourcePtr source = NAheadSource::Wrap(NStreamSplitter::Open(kind, file, { 0, file->GetSize() }), file->GetSize());
        return source;
    };

    QByteArray head(NTarParser::BLOCK_SIZE, Qt::Uninitialized);
    // Only the start is needed here, so do not unpack more on other threads.
    const NSourcePtr start = NStreamPacker::Open(kind, std::make_unique<NFileSource>(file, 0, file->GetSize()));
    head.truncate(static_cast<qsizetype>(start->ReadFully(reinterpret_cast<quint8*>(head.data()), NTarParser::BLOCK_SIZE)));
    NArchiveReaderPtr reader;
    if(NTarParser::IsMatch(head))
    {
        reader = NTarParser(NContainer(open)).Parse();
    }
    else if(NCpioParser::IsMatch(head))
    {
        reader = NCpioParser(NContainer(open)).Parse();
    }
    else if(NAppleArchiveParser::IsMatch(head))
    {
        reader = NAppleArchiveParser(NContainer(open)).Parse();
    }
    else
    {
        auto single = std::make_unique<NPackedReader>();
        single->AddFile(MakeEntry(file, kind), std::nullopt, std::nullopt, open);
        reader = std::move(single);
    }
    return reader;
}

}
