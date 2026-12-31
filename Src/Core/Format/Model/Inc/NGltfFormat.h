#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// glTF scenes (.glb, .gltf) and what is built on them, such as avatars (.vrm)
class NGltfFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
