#include "NEggFormat.h"

#include "NEggParser.h"

namespace NoAdZip
{

QStringList NEggFormat::GetSuffixes() const
{
    return { QStringLiteral("egg") };
}

bool NEggFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NEggParser::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NEggFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NEggParser(file).Parse();
    return reader;
}

}
