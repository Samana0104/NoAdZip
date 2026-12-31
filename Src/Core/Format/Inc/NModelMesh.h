#pragma once

#include <QString>

namespace NoAdZip
{

// Where a mesh is in the scene: x' = x * m[0] + y * m[4] + z * m[8] + m[12], and so on
class NModelPlace final
{
public:
    std::array<double, 16> cells{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

    [[nodiscard]] static NModelPlace Move(double x, double y, double z);
    [[nodiscard]] static NModelPlace Scale(double x, double y, double z);
    // A quaternion of any length
    [[nodiscard]] static NModelPlace Turn(double x, double y, double z, double w);
    // Around one axis (0 to 2), in degrees
    [[nodiscard]] static NModelPlace TurnAxis(int axis, double degrees);
    // For matrices that are stored the other way around
    [[nodiscard]] NModelPlace Transpose() const;
    [[nodiscard]] NModelPlace Invert() const;

    [[nodiscard]] std::array<double, 3> MapPoint(double x, double y, double z) const;
    [[nodiscard]] double GetDeterminant() const;

    [[nodiscard]] bool operator==(const NModelPlace& other) const = default;
};

// first is applied to the points before second.
[[nodiscard]] NModelPlace operator*(const NModelPlace& second, const NModelPlace& first);

struct NModelMaterial
{
    QString name;
    std::array<double, 3> color{ 0.8, 0.8, 0.8 };
    double alpha = 1;
    QString texture; // path in the archive or a name that the model gives, may be empty
};

// The shape of one thing in a 3D model
struct NModelMesh
{
    static constexpr quint32 NONE = 0xFFFFFFFF;

    struct NCorner
    {
        quint32 point = 0;
        quint32 coord = NONE;
        quint32 normal = NONE;
    };
    struct NFace
    {
        size_t end = 0; // corners before this belong to the face or to an earlier one
        int material = -1;
    };

    std::vector<std::array<float, 3>> points;
    std::vector<std::array<float, 3>> colors; // empty, or one for each point
    std::vector<std::array<float, 2>> coords; // places in the texture, starting at the bottom left
    std::vector<std::array<float, 3>> normals;
    std::vector<NCorner> corners;
    std::vector<NFace> faces; // two corners are a line, and one is a point

    // Ends a face with the corners that were added since the last one.
    void EndFace(int material = -1);
    void AddTriangle(quint32 first, quint32 second, quint32 third, int material = -1);
};

using NModelMeshPtr = std::shared_ptr<const NModelMesh>;

}
