#include "NNsisFormat.h"

#include "NNsisParser.h"

namespace NoAdZip
{

QStringList NNsisFormat::GetSuffixes() const
{
    return {}; // programs, which are not opened by their name
}

bool NNsisFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NNsisParser::FindData(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NNsisFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NNsisParser(file).Parse();
    return reader;
}

}
