#include "NCabFormat.h"

#include "NCabParser.h"
#include "NProgramFile.h"

namespace NoAdZip
{

QStringList NCabFormat::GetSuffixes() const
{
    return { QStringLiteral("cab"), QStringLiteral("msu") };
}

bool NCabFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindStart(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NCabFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NCabParser(file, FindStart(*file).value_or(0)).Parse();
    return reader;
}

std::optional<quint64> NCabFormat::FindStart(const NFileReader& file)
{
    std::optional<quint64> start;
    if(NCabParser::IsStart(file, 0))
    {
        start = 0;
    }
    else
    {
        start = NProgramFile::FindArchive(file, QByteArrayLiteral("MSCF\0\0\0\0"), [&file](quint64 offset)
                                          {
                                              const bool isStart = NCabParser::IsStart(file, offset);
                                              return isStart;
                                          });
    }
    return start;
}

}
