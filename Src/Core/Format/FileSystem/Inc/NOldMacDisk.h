#pragma once

#include "NArchiveReader.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The disks of old Macs: HFS, and MFS before it. Resources and the kind of a file go into a "._" file next to it.
class NOldMacDisk final
{
public:
    NOldMacDisk() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] static NArchiveReaderPtr Open(const NFileReaderPtr& file);

    static constexpr quint64 HEADER_OFFSET = 1024;
    static constexpr quint64 SECTOR_SIZE = 512;
    static constexpr quint16 MFS_MARK = 0xD2D7;
    static constexpr quint16 HFS_MARK = 0x4244;
};

}
