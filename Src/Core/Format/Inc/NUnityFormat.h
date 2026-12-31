#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Games made with Unity: packs of files (AssetBundle), and files with assets, of which pictures, texts, and sounds are
// saved in a form that other programs can open
class NUnityFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
