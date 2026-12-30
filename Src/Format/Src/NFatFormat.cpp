#include "NFatFormat.h"

#include "NFatParser.h"

namespace NoAdZip
{

QStringList NFatFormat::GetSuffixes() const
{
    return { QStringLiteral("img"), QStringLiteral("ima"), QStringLiteral("vfd"), QStringLiteral("st") };
}

bool NFatFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = !NFatParser::FindAll(file).empty();
    return isMatch;
}

NArchiveReaderPtr NFatFormat::Open(const NFileReaderPtr& file) const
{
    const std::vector<quint64> starts = NFatParser::FindAll(*file);
    auto reader = std::make_unique<NPackedReader>();
    for(size_t index = 0; index < starts.size(); index++)
    {
        // Each partition gets its own folder if there are several.
        const QString prefix = starts.size() > 1 ? QString::number(index + 1) + QLatin1Char('/') : QString();
        NFatParser(file, starts[index]).AddTo(*reader, prefix);
    }
    return reader;
}

}
