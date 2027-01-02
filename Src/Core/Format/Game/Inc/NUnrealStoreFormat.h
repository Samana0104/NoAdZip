#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The newer packs of the Unreal Engine: a list (UTOC) and files with the data (UCAS) next to it. Either one can be opened.
class NUnrealStoreFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

private:
    // The list that belongs to this file, or an empty path if the file is the list
    [[nodiscard]] static QString GetListPath(const NFileReader& file);
};

}
