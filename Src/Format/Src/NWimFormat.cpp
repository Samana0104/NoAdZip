#include "NWimFormat.h"

#include "NWimParser.h"

namespace NoAdZip
{

QStringList NWimFormat::GetSuffixes() const
{
    return { QStringLiteral("wim"), QStringLiteral("esd"), QStringLiteral("swm") };
}

bool NWimFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NWimParser::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NWimFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NWimParser(file).Parse();
    return reader;
}

}
