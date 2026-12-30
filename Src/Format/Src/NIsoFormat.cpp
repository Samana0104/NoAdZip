#include "NIsoFormat.h"

#include "NIsoParser.h"
#include "NUdfParser.h"

namespace NoAdZip
{

QStringList NIsoFormat::GetSuffixes() const
{
    return { QStringLiteral("iso"), QStringLiteral("udf") };
}

bool NIsoFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NIsoParser::IsMatch(file) || NUdfParser::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NIsoFormat::Open(const NFileReaderPtr& file) const
{
    // Discs with both file systems often have only a note in the ISO 9660 part.
    NArchiveReaderPtr reader;
    if(NUdfParser::IsMatch(*file))
    {
        reader = NUdfParser(file).Parse();
    }
    else
    {
        reader = NIsoParser(file).Parse();
    }
    return reader;
}

}
