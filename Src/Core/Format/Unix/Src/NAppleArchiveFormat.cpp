#include "NAppleArchiveFormat.h"

#include "NAppleArchiveParser.h"

namespace NoAdZip
{

QStringList NAppleArchiveFormat::GetSuffixes() const
{
    return { QStringLiteral("aar"), QStringLiteral("yaa") };
}

bool NAppleArchiveFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NAppleArchiveParser::IsMatch(file.Peek(0, sizeof(quint32)));
    return isMatch;
}

NArchiveReaderPtr NAppleArchiveFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NAppleArchiveParser(NContainer(file)).Parse();
    return reader;
}

}
