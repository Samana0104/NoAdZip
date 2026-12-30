#include "NSquashFormat.h"

#include "NSquashParser.h"

namespace NoAdZip
{

QStringList NSquashFormat::GetSuffixes() const
{
    return { QStringLiteral("squashfs"), QStringLiteral("sqsh"), QStringLiteral("sfs"), QStringLiteral("snap"), QStringLiteral("appimage") };
}

bool NSquashFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NSquashImage::Find(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NSquashFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<quint64> start = NSquashImage::Find(*file);
    if(!start)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NSquashParser(file, *start).Parse();
    return reader;
}

}
