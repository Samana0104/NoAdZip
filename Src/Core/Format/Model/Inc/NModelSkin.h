#pragma once

#include "NModelInput.h"
#include "NPngImage.h"

namespace NoAdZip
{

// Old games have one picture for a whole model, so the pictures and colors of all materials are put below each other.
class NModelSkin final
{
public:
    // Throws UNSUPPORTED if a picture is not PNG.
    explicit NModelSkin(const NModelInput& model);

    [[nodiscard]] const NPixels& GetPixels() const;
    // Where the corners of a face are in the picture, in pixels from the top left
    using NPlaces = std::array<std::array<double, 2>, 3>;
    [[nodiscard]] NPlaces MapFace(const NModelMesh& shape, const std::array<NModelMesh::NCorner, 3>& corners, size_t material) const;

    // The picture of a material, or a small one with its color
    [[nodiscard]] static NPixels MakePicture(const NModelInput& model, const NModelInput::NMaterial& material);
    // Moves a face into the picture, if the picture is repeated. The places count from the top left.
    [[nodiscard]] static NPlaces GetCoords(const NModelMesh& shape, const std::array<NModelMesh::NCorner, 3>& corners);

private:
    struct NArea
    {
        quint32 top = 0;
        quint32 width = 0;
        quint32 height = 0;
    };

    NPixels pixels;
    std::vector<NArea> areas; // of the materials
};

}
