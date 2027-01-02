#include "NInnoFormat.h"

#include "NInnoParser.h"

namespace NoAdZip
{

QStringList NInnoFormat::GetSuffixes() const
{
    return {}; // programs, which are not opened by their name
}

bool NInnoFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NInnoParser::FindData(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NInnoFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NInnoParser(file).Parse();
    return reader;
}

}
