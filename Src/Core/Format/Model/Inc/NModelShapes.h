#pragma once

#include "NModelMesh.h"

namespace NoAdZip
{

// Meshes for the simple shapes that scenes describe only by their sizes. All of them are around the origin and stand along the Y axis.
class NModelShapes final
{
public:
    NModelShapes() = delete;

    [[nodiscard]] static NModelMesh MakeBox(double width, double height, double depth);
    [[nodiscard]] static NModelMesh MakeSphere(double radius);
    // A cylinder or a cone. A radius of 0 makes a tip.
    [[nodiscard]] static NModelMesh MakeCylinder(double topRadius, double bottomRadius, double height, bool hasTop = true, bool hasBottom = true, bool hasSide = true);
    // height: of the part between the two half spheres
    [[nodiscard]] static NModelMesh MakeCapsule(double radius, double height);
    // Lies flat.
    [[nodiscard]] static NModelMesh MakePlane(double width, double depth);
};

}
