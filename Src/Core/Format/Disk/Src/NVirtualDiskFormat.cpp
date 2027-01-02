#include "NVirtualDiskFormat.h"

#include "NVirtualDisk.h"

namespace NoAdZip
{

QStringList NVirtualDiskFormat::GetSuffixes() const
{
    return { QStringLiteral("vhd"), QStringLiteral("vhdx"), QStringLiteral("vdi"), QStringLiteral("qcow2"), QStringLiteral("qcow"), QStringLiteral("vmdk") };
}

bool NVirtualDiskFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NVirtualDisk::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NVirtualDiskFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NVirtualDisk::Read(file).Finish();
    return reader;
}

}
