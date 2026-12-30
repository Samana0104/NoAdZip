#include "NCompoundFormat.h"

#include "NCompoundParser.h"
#include "NMsiPackage.h"

namespace NoAdZip
{

QStringList NCompoundFormat::GetSuffixes() const
{
    return { QStringLiteral("msi"), QStringLiteral("msp") };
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
        reader = NCompoundParser(file).Parse();
    }
    return reader;
}

}
