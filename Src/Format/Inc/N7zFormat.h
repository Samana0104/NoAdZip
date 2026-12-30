#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// 7z archives, also inside programs that unpack themselves
class N7zFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

private:
    // Returns the start of the archive in the file.
    [[nodiscard]] static std::optional<quint64> FindStart(const NFileReader& file);
};

}
