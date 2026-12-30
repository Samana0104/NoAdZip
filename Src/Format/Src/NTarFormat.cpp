#include "NTarFormat.h"

#include "NTarParser.h"

namespace NoAdZip
{

QStringList NTarFormat::GetSuffixes() const
{
    return { QStringLiteral("tar") };
}

bool NTarFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NTarParser::IsMatch(file.Peek(0, NTarParser::BLOCK_SIZE));
    return isMatch;
}

NArchiveReaderPtr NTarFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NTarParser(NContainer(file)).Parse();
    return reader;
}

}
