#include "NWrappedFormat.h"

#include "NDiskVolumes.h"

namespace NoAdZip
{

QStringList NWrappedFormat::GetSuffixes() const
{
    return { QStringLiteral("img"), QStringLiteral("luks") };
}

bool NWrappedFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NDiskVolumes::IsWrapped(file);
    return isMatch;
}

NArchiveReaderPtr NWrappedFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(file, std::nullopt);
    return reader;
}

}
