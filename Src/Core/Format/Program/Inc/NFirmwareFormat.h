#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The firmware of computers (UEFI): images of flash chips, single volumes, and updates
class NFirmwareFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

private:
    static constexpr quint64 MAX_SIZE = 512ULL * 1024 * 1024;
};

}
