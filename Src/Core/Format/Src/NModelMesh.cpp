#include "NModelMesh.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SIDE = 4;

}

NModelPlace NModelPlace::Move(double x, double y, double z)
{
    NModelPlace place;
    place.cells[12] = x;
    place.cells[13] = y;
    place.cells[14] = z;
    return place;
}

NModelPlace NModelPlace::Scale(double x, double y, double z)
{
    NModelPlace place;
    place.cells[0] = x;
    place.cells[5] = y;
    place.cells[10] = z;
    return place;
}

NModelPlace NModelPlace::Turn(double x, double y, double z, double w)
{
    const double length = x * x + y * y + z * z + w * w;
    NModelPlace place;
    if(length <= 0 || !std::isfinite(length))
    {
        return place;
    }
    const double scale = 2 / length;
    place.cells = { 1 - scale * (y * y + z * z), scale * (x * y + z * w), scale * (x * z - y * w), 0,
                    scale * (x * y - z * w), 1 - scale * (x * x + z * z), scale * (y * z + x * w), 0,
                    scale * (x * z + y * w), scale * (y * z - x * w), 1 - scale * (x * x + y * y), 0,
                    0, 0, 0, 1 };
    return place;
}

NModelPlace NModelPlace::TurnAxis(int axis, double degrees)
{
    constexpr double HALF_CIRCLE = 360;
    const double half = degrees * std::numbers::pi / HALF_CIRCLE;
    std::array<double, 3> direction{};
    direction[static_cast<size_t>(axis)] = std::sin(half);
    const NModelPlace place = Turn(direction[0], direction[1], direction[2], std::cos(half));
    return place;
}

NModelPlace NModelPlace::Transpose() const
{
    NModelPlace place;
    for(size_t row = 0; row < SIDE; row++)
    {
        for(size_t column = 0; column < SIDE; column++)
        {
            place.cells[row * SIDE + column] = this->cells[column * SIDE + row];
        }
    }
    return place;
}

NModelPlace NModelPlace::Invert() const
{
    // Only for places that move, turn, and scale. One that flattens the mesh has no inverse and gives the place that changes nothing.
    const double determinant = GetDeterminant();
    NModelPlace place;
    if(determinant == 0 || !std::isfinite(determinant))
    {
        return place;
    }
    const auto& cell = this->cells;
    for(size_t row = 0; row < 3; row++)
    {
        for(size_t column = 0; column < 3; column++)
        {
            const size_t firstRow = (column + 1) % 3 * SIDE;
            const size_t secondRow = (column + 2) % 3 * SIDE;
            const size_t first = (row + 1) % 3;
            const size_t second = (row + 2) % 3;
            place.cells[row * SIDE + column] = (cell[firstRow + first] * cell[secondRow + second] - cell[firstRow + second] * cell[secondRow + first]) / determinant;
        }
    }
    const std::array<double, 3> moved = place.MapPoint(cell[12], cell[13], cell[14]);
    place.cells[12] = -moved[0];
    place.cells[13] = -moved[1];
    place.cells[14] = -moved[2];
    return place;
}

std::array<double, 3> NModelPlace::MapPoint(double x, double y, double z) const
{
    const auto& cell = this->cells;
    return { x * cell[0] + y * cell[4] + z * cell[8] + cell[12], x * cell[1] + y * cell[5] + z * cell[9] + cell[13], x * cell[2] + y * cell[6] + z * cell[10] + cell[14] };
}

double NModelPlace::GetDeterminant() const
{
    const auto& cell = this->cells;
    return cell[0] * (cell[5] * cell[10] - cell[6] * cell[9]) - cell[1] * (cell[4] * cell[10] - cell[6] * cell[8]) + cell[2] * (cell[4] * cell[9] - cell[5] * cell[8]);
}

NModelPlace operator*(const NModelPlace& second, const NModelPlace& first)
{
    NModelPlace place;
    for(size_t row = 0; row < SIDE; row++)
    {
        for(size_t column = 0; column < SIDE; column++)
        {
            double sum = 0;
            for(size_t step = 0; step < SIDE; step++)
            {
                sum += first.cells[row * SIDE + step] * second.cells[step * SIDE + column];
            }
            place.cells[row * SIDE + column] = sum;
        }
    }
    return place;
}

void NModelMesh::EndFace(int material)
{
    const size_t start = this->faces.empty() ? 0 : this->faces.back().end;
    if(this->corners.size() > start)
    {
        this->faces.push_back({ this->corners.size(), material });
    }
}

void NModelMesh::AddTriangle(quint32 first, quint32 second, quint32 third, int material)
{
    for(const quint32 point : { first, second, third })
    {
        this->corners.push_back({ point, NONE, NONE });
    }
    EndFace(material);
}

}
