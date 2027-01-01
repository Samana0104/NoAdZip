#include "NModelShapes.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SIDES = 32; // of everything that is round
constexpr quint32 RINGS = 16; // from the top to the bottom of a sphere

[[nodiscard]] std::array<float, 3> ToPoint(double x, double y, double z)
{
    return { static_cast<float>(x), static_cast<float>(y), static_cast<float>(z) };
}

void AddFace(NModelMesh& mesh, std::initializer_list<quint32> points)
{
    for(const quint32 point : points)
    {
        mesh.corners.push_back({ point });
    }
    mesh.EndFace();
}

struct NRing
{
    double radius = 0;
    double y = 0;
};

// Turns an outline around the Y axis. rings: from the top to the bottom
[[nodiscard]] NModelMesh Spin(std::span<const NRing> rings)
{
    NModelMesh mesh;
    std::vector<quint32> starts;
    for(const NRing& ring : rings)
    {
        starts.push_back(static_cast<quint32>(mesh.points.size()));
        const quint32 count = ring.radius == 0 ? 1 : SIDES;
        for(quint32 side = 0; side < count; side++)
        {
            const double angle = 2 * std::numbers::pi * side / SIDES;
            mesh.points.push_back(ToPoint(ring.radius * std::sin(angle), ring.y, ring.radius * std::cos(angle)));
        }
    }
    for(size_t ring = 0; ring + 1 < rings.size(); ring++)
    {
        const bool isTopTip = rings[ring].radius == 0;
        const bool isBottomTip = rings[ring + 1].radius == 0;
        for(quint32 side = 0; side < SIDES && !(isTopTip && isBottomTip); side++)
        {
            const quint32 next = (side + 1) % SIDES;
            const quint32 top = starts[ring];
            const quint32 bottom = starts[ring + 1];
            if(isTopTip)
            {
                AddFace(mesh, { top, bottom + side, bottom + next });
            }
            else if(isBottomTip)
            {
                AddFace(mesh, { top + side, bottom, top + next });
            }
            else
            {
                AddFace(mesh, { top + side, bottom + side, bottom + next, top + next });
            }
        }
    }
    return mesh;
}

// A round lid. The points can be used by the side too, which would make it look bent, so it has its own.
void AddLid(NModelMesh& mesh, double radius, double y, bool isTop)
{
    const quint32 start = static_cast<quint32>(mesh.points.size());
    for(quint32 side = 0; side < SIDES; side++)
    {
        const double angle = 2 * std::numbers::pi * (isTop ? side : SIDES - side) / SIDES;
        mesh.points.push_back(ToPoint(radius * std::sin(angle), y, radius * std::cos(angle)));
        mesh.corners.push_back({ start + side });
    }
    mesh.EndFace();
}

}

NModelMesh NModelShapes::MakeBox(double width, double height, double depth)
{
    NModelMesh mesh;
    for(const double z : { -0.5, 0.5 })
    {
        for(const double y : { -0.5, 0.5 })
        {
            for(const double x : { -0.5, 0.5 })
            {
                mesh.points.push_back(ToPoint(x * width, y * height, z * depth));
            }
        }
    }
    AddFace(mesh, { 4, 5, 7, 6 });
    AddFace(mesh, { 1, 0, 2, 3 });
    AddFace(mesh, { 5, 1, 3, 7 });
    AddFace(mesh, { 0, 4, 6, 2 });
    AddFace(mesh, { 6, 7, 3, 2 });
    AddFace(mesh, { 0, 1, 5, 4 });
    return mesh;
}

NModelMesh NModelShapes::MakeSphere(double radius)
{
    const NModelMesh mesh = MakeCapsule(radius, 0);
    return mesh;
}

NModelMesh NModelShapes::MakeCylinder(double topRadius, double bottomRadius, double height, bool hasTop, bool hasBottom, bool hasSide)
{
    NModelMesh mesh;
    if(hasSide)
    {
        mesh = Spin(std::array{ NRing{ topRadius, height / 2 }, NRing{ bottomRadius, -height / 2 } });
    }
    if(hasTop && topRadius != 0)
    {
        AddLid(mesh, topRadius, height / 2, true);
    }
    if(hasBottom && bottomRadius != 0)
    {
        AddLid(mesh, bottomRadius, -height / 2, false);
    }
    return mesh;
}

NModelMesh NModelShapes::MakeCapsule(double radius, double height)
{
    std::vector<NRing> rings;
    for(quint32 ring = 0; ring <= RINGS; ring++)
    {
        const double angle = std::numbers::pi * ring / RINGS;
        const bool isTip = ring == 0 || ring == RINGS;
        const double side = ring < RINGS / 2 ? height / 2 : -height / 2;
        if(ring == RINGS / 2 && height != 0)
        {
            rings.push_back({ radius, height / 2 });
        }
        rings.push_back({ isTip ? 0 : radius * std::sin(angle), radius * std::cos(angle) + side });
    }
    const NModelMesh mesh = Spin(rings);
    return mesh;
}

NModelMesh NModelShapes::MakePlane(double width, double depth)
{
    NModelMesh mesh;
    mesh.points = { ToPoint(-width / 2, 0, depth / 2), ToPoint(width / 2, 0, depth / 2), ToPoint(width / 2, 0, -depth / 2), ToPoint(-width / 2, 0, -depth / 2) };
    AddFace(mesh, { 0, 1, 2, 3 });
    return mesh;
}

}
