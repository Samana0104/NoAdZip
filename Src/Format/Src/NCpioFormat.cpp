#include "NCpioFormat.h"

#include "NCpioParser.h"

namespace NoAdZip
{

QStringList NCpioFormat::GetSuffixes() const
{
    return { QStringLiteral("cpio") };
}

bool NCpioFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NCpioParser::IsMatch(file.Peek(0, NCpioParser::MAGIC_SIZE));
    return isMatch;
}

NArchiveReaderPtr NCpioFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NCpioParser(NContainer(file)).Parse();
    return reader;
}

}
