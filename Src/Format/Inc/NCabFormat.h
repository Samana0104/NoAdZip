#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Windows cabinet files, also split ones and ones inside setup programs
class NCabFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

private:
    // Returns the start of the cabinet in the file.
    [[nodiscard]] static std::optional<quint64> FindStart(const NFileReader& file);
};

}
