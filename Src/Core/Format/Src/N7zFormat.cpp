#include "N7zFormat.h"

#include "N7zParser.h"
#include "NProgramFile.h"

namespace NoAdZip
{

QStringList N7zFormat::GetSuffixes() const
{
    return { QStringLiteral("7z"), QStringLiteral("cb7") };
}

bool N7zFormat::IsMatch(const NFileReader& file) const
{
    // Also accept a damaged start, so that the user gets the right message.
    return file.Peek(0, 6) == "7z\xBC\xAF\x27\x1C" || FindStart(file).has_value();
}

NArchiveReaderPtr N7zFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<quint64> start = FindStart(*file);
    if(!start)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = N7zParser(file, *start).Parse();
    return reader;
}

std::optional<quint64> N7zFormat::FindStart(const NFileReader& file)
{
    std::optional<quint64> start;
    if(N7zParser::IsStart(file, 0))
    {
        start = 0;
    }
    else
    {
        start = NProgramFile::FindArchive(file, QByteArrayLiteral("7z\xBC\xAF\x27\x1C"), [&file](quint64 offset)
                                          {
                                              const bool isStart = N7zParser::IsStart(file, offset);
                                              return isStart;
                                          });
    }
    return start;
}

}
