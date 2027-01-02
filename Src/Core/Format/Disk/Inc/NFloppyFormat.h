#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of floppy disks with something around them: DiskCopy of old Macs, MSA of the Atari ST, and DMS of the Amiga
class NFloppyFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // The sum that DiskCopy stores
    [[nodiscard]] static quint32 GetSum(std::span<const quint8> data);

    static constexpr quint64 COPY_HEADER_SIZE = 84; // of DiskCopy
    static constexpr quint16 COPY_MARK = 0x0100;    // at the end of this header
    static constexpr quint16 TRACK_MARK = 0x0E0F;   // of MSA
    static constexpr quint8 TRACK_RUN = 0xE5;
    static constexpr qsizetype MASHER_HEADER_SIZE = 56; // of DMS
    static constexpr qsizetype MASHER_TRACK_SIZE = 20;
};

}
