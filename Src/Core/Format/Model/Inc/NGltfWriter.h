#pragma once

#include "NModelInput.h"
#include "NModelWriter.h"

namespace NoAdZip
{

// Scenes for the web (.glb and .gltf). Everything is in the one file.
class NGltfWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // A whole .glb file
    [[nodiscard]] static std::vector<quint8> MakeBinary(const NModelInput& model);
    // The same from its two parts
    [[nodiscard]] static std::vector<quint8> MakeBinary(QByteArray text, std::span<const quint8> data);
};

}
