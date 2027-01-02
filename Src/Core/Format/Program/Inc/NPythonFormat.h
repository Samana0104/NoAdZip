#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs in Python that PyInstaller made. The code stays compiled (pyc).
class NPythonFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
