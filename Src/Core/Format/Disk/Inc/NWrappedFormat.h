#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of encrypted partitions (LUKS, BitLocker), and of parts of a RAID or of a group of volumes
class NWrappedFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
