#include "NCompoundFormat.h"

#include "NCompoundParser.h"
#include "NMsiPackage.h"
#include "NNestedReader.h"
#include "NOfficeCipher.h"
#include "NOfficeFiles.h"
#include "NOutlookMessage.h"
#include "NZipFormat.h"

namespace NoAdZip
{

namespace
{

// Documents show their texts, pictures, and attached files. The streams are in a folder of their own, because only the program understands them.
[[nodiscard]] NArchiveReaderPtr OpenDocument(const NFileReaderPtr& file)
{
    NCompoundParser parser(file);
    NArchiveReaderPtr stored = parser.Parse();
    const NFileReaderPtr info = parser.GetStreams().value(QStringLiteral("EncryptionInfo"));
    const NFileReaderPtr package = parser.GetStreams().value(QStringLiteral("EncryptedPackage"));
    NArchiveReaderPtr reader;
    if(info && package)
    {
        reader = NZipFormat().Open(NOfficePackageCipher::Open(*info, package));
        return reader;
    }

    std::unique_ptr<NPackedReader> found;
    if(NOutlookMessage::IsMatch(parser.GetStreams()))
    {
        found = NOutlookMessage::Open(parser.GetStreams());
    }
    else
    {
        found = std::make_unique<NPackedReader>();
        NOfficeFiles::AddStreams(*found, parser.GetStreams(), QString(), 0);
    }
    if(found->GetEntries().isEmpty() && !found->GetListError())
    {
        return stored;
    }
    const QString folder = found->GetEntries().isEmpty() ? QString() : QStringLiteral("streams/");
    auto both = std::make_unique<NNestedReader>();
    both->Add(std::move(found), [](const QString& path)
              {
                  return path;
              });
    both->Add(std::move(stored), [&folder](const QString& path)
              {
                  return folder + path;
              });
    reader = std::move(both);
    return reader;
}

}

QStringList NCompoundFormat::GetSuffixes() const
{
    const QString names = QStringLiteral("msi msp doc dot xls xlt xla ppt pps pot hwp hwt max msg oft");
    const QStringList suffixes = names.split(QLatin1Char(' '));
    return suffixes;
}

bool NCompoundFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NCompoundParser::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NCompoundFormat::Open(const NFileReaderPtr& file) const
{
    QHash<QString, std::vector<NExtent>> streams = NCompoundParser(file).FindStreams();
    NArchiveReaderPtr reader;
    if(streams.contains(QStringLiteral("!_StringPool")))
    {
        try
        {
            reader = NMsiPackage(file, std::move(streams)).Open();
        }
        catch(const NArchiveError& error)
        {
            const bool isUnreadable = error.GetKind() == NArchiveErrorKind::READ_FAILED || error.GetKind() == NArchiveErrorKind::CANCELED;
            if(isUnreadable)
            {
                throw;
            }
            reader.reset(); // show what is in the file without the tables
        }
    }
    if(!reader)
    {
        reader = OpenDocument(file);
    }
    return reader;
}

}
