#include "NVoxelWriter.h"

#include "NByteBuilder.h"
#include "NColorTable.h"
#include "NModelSkin.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView DETAIL{ "detail" };
constexpr size_t CORNERS = 3;
constexpr size_t AXES = 3;
constexpr int MAX_SIDE = 256;
constexpr quint8 OPAQUE_VALUE = 255;

using NPlace = std::array<double, AXES>;
using NCell = std::array<int, AXES>;

// The cubes of the model, and their colors
class NCubes final
{
public:
    NCubes(const NModelInput& model, int detail)
    {
        FindSize(model, detail);
        this->cells.resize(size_t(this->size[0]) * size_t(this->size[1]) * size_t(this->size[2]));
        const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
        std::vector<NPixels> pictures;
        for(const NModelInput::NMaterial& material : materials)
        {
            pictures.push_back(NModelSkin::MakePicture(model, material));
        }
        for(const NModelInput::NMesh& mesh : model.GetMeshes())
        {
            NModelInput::ForEachTriangle(mesh.shape, [&](const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
                                         {
                                             AddFace(mesh.shape, corners, pictures[model.GetMaterialNumber(material)]);
                                         });
        }
        Fill();
    }

    [[nodiscard]] const NCell& GetSize() const
    {
        return this->size;
    }

    // Four bytes for each: red, green, blue, and whether something is there
    [[nodiscard]] const std::vector<std::array<quint8, NPngImage::PIXEL_SIZE>>& GetCells() const
    {
        return this->cells;
    }

private:
    void FindSize(const NModelInput& model, int detail)
    {
        NPlace most{};
        bool isFirst = true;
        bool isWhole = true; // All points are where the corners of cubes can be.
        for(const NModelInput::NMesh& mesh : model.GetMeshes())
        {
            for(const std::array<float, AXES>& point : mesh.shape.points)
            {
                for(size_t axis = 0; axis < AXES; axis++)
                {
                    const double value = point[axis];
                    this->start[axis] = isFirst ? value : std::min(this->start[axis], value);
                    most[axis] = isFirst ? value : std::max(most[axis], value);
                    isWhole = isWhole && value == std::floor(value);
                }
                isFirst = false;
            }
        }
        const double longest = std::max({ most[0] - this->start[0], most[1] - this->start[1], most[2] - this->start[2] });
        this->scale = isWhole && longest <= MAX_SIDE && longest > 1 ? 1 : longest > 0 ? detail / longest
                                                                                      : 1;
        for(size_t axis = 0; axis < AXES; axis++)
        {
            this->size[axis] = std::clamp(static_cast<int>(std::ceil((most[axis] - this->start[axis]) * this->scale - NEARLY)), 1, MAX_SIDE);
        }
    }

    [[nodiscard]] size_t GetIndex(const NCell& cell) const
    {
        return (static_cast<size_t>(cell[2]) * static_cast<size_t>(this->size[1]) + static_cast<size_t>(cell[1])) * static_cast<size_t>(this->size[0]) + static_cast<size_t>(cell[0]);
    }

    void AddFace(const NModelMesh& shape, const std::array<NModelMesh::NCorner, CORNERS>& corners, const NPixels& picture)
    {
        std::array<NPlace, CORNERS> points{};
        std::array<NPlace, CORNERS> colors{};
        for(size_t corner = 0; corner < CORNERS; corner++)
        {
            for(size_t axis = 0; axis < AXES; axis++)
            {
                points[corner][axis] = (shape.points[corners[corner].point][axis] - this->start[axis]) * this->scale;
                colors[corner][axis] = shape.colors.empty() ? 0 : shape.colors[corners[corner].point][axis];
            }
        }
        const NModelSkin::NPlaces coords = NModelSkin::GetCoords(shape, corners);
        NPlace along{};
        NPlace across{};
        double longest = 0;
        for(size_t axis = 0; axis < AXES; axis++)
        {
            along[axis] = points[1][axis] - points[0][axis];
            across[axis] = points[2][axis] - points[0][axis];
            longest = std::max({ longest, std::abs(along[axis]), std::abs(across[axis]), std::abs(across[axis] - along[axis]) });
        }
        NPlace normal{ along[1] * across[2] - along[2] * across[1], along[2] * across[0] - along[0] * across[2], along[0] * across[1] - along[1] * across[0] };
        const double length = std::hypot(normal[0], normal[1], normal[2]);
        for(double& value : normal)
        {
            value = length > 0 ? value / length : 0;
        }
        // Looks at enough places of the face to meet each cube.
        constexpr int PLACES_PER_CUBE = 2;
        const int steps = std::max(static_cast<int>(std::ceil(longest * PLACES_PER_CUBE)), 1);
        for(int row = 0; row < steps; row++)
        {
            for(int column = 0; column < steps - row; column++)
            {
                for(const double middle : { 1.0 / 3, 2.0 / 3 })
                {
                    const double second = (column + middle) / steps;
                    const double third = (row + middle) / steps;
                    const double first = 1 - second - third;
                    if(first < 0)
                    {
                        continue; // the other half of the last square
                    }
                    const auto mix = [first, second, third](const auto& values, size_t axis)
                    {
                        return values[0][axis] * first + values[1][axis] * second + values[2][axis] * third;
                    };
                    NCell cell{};
                    for(size_t axis = 0; axis < AXES; axis++)
                    {
                        // The cube is behind the face.
                        constexpr double HALF = 0.5;
                        cell[axis] = std::clamp(static_cast<int>(std::floor(mix(points, axis) - normal[axis] * HALF)), 0, this->size[axis] - 1);
                    }
                    std::array<quint8, NPngImage::PIXEL_SIZE>& target = this->cells[GetIndex(cell)];
                    if(shape.colors.empty())
                    {
                        const size_t x = std::min(static_cast<size_t>(std::max(mix(coords, 0), 0.0) * picture.width), size_t{ picture.width } - 1);
                        const size_t y = std::min(static_cast<size_t>(std::max(mix(coords, 1), 0.0) * picture.height), size_t{ picture.height } - 1);
                        std::copy_n(picture.data.begin() + static_cast<ptrdiff_t>((y * picture.width + x) * NPngImage::PIXEL_SIZE), AXES, target.begin());
                    }
                    else
                    {
                        constexpr double WHITE = 255;
                        for(size_t channel = 0; channel < AXES; channel++)
                        {
                            target[channel] = static_cast<quint8>(std::lround(std::clamp(mix(colors, channel), 0.0, 1.0) * WHITE));
                        }
                    }
                    target.back() = OPAQUE_VALUE;
                }
            }
        }
    }

    void ForEachNeighbor(const NCell& cell, const std::function<void(const NCell& neighbor)>& use) const
    {
        for(size_t axis = 0; axis < AXES; axis++)
        {
            for(const int step : { -1, 1 })
            {
                NCell neighbor = cell;
                neighbor[axis] += step;
                if(neighbor[axis] >= 0 && neighbor[axis] < this->size[axis])
                {
                    use(neighbor);
                }
            }
        }
    }

    // Fills what cannot be reached from the outside, with the colors next to it.
    void Fill()
    {
        std::vector<bool> isOutside(this->cells.size());
        std::vector<NCell> open;
        const auto visit = [this, &isOutside, &open](const NCell& cell)
        {
            const size_t index = GetIndex(cell);
            if(!isOutside[index] && this->cells[index].back() == 0)
            {
                isOutside[index] = true;
                open.push_back(cell);
            }
        };
        const auto forEachCell = [this](const auto& use)
        {
            for(int z = 0; z < this->size[2]; z++)
            {
                for(int y = 0; y < this->size[1]; y++)
                {
                    for(int x = 0; x < this->size[0]; x++)
                    {
                        use(NCell{ x, y, z });
                    }
                }
            }
        };
        forEachCell([this, &visit](const NCell& cell)
                    {
                        bool isAtEdge = false;
                        for(size_t axis = 0; axis < AXES; axis++)
                        {
                            isAtEdge = isAtEdge || cell[axis] == 0 || cell[axis] == this->size[axis] - 1;
                        }
                        if(isAtEdge)
                        {
                            visit(cell);
                        }
                    });
        while(!open.empty())
        {
            const NCell cell = open.back();
            open.pop_back();
            ForEachNeighbor(cell, visit);
        }
        forEachCell([this, &open](const NCell& cell)
                    {
                        if(this->cells[GetIndex(cell)].back() != 0)
                        {
                            open.push_back(cell);
                        }
                    });
        while(!open.empty())
        {
            const NCell cell = open.back();
            open.pop_back();
            ForEachNeighbor(cell, [this, &isOutside, &open, &cell](const NCell& neighbor)
                            {
                                const size_t index = GetIndex(neighbor);
                                if(!isOutside[index] && this->cells[index].back() == 0)
                                {
                                    this->cells[index] = this->cells[GetIndex(cell)];
                                    open.push_back(neighbor);
                                }
                            });
        }
    }

    static constexpr double NEARLY = 1e-6;

    NPlace start{};
    double scale = 1;
    NCell size{};
    std::vector<std::array<quint8, NPngImage::PIXEL_SIZE>> cells;
};

void AddChunk(NByteBuilder& out, const char* name, const NByteBuilder& content, quint32 childSize = 0)
{
    out.AddBytes(QByteArray(name));
    out.AddLe(NPackField::Fit<quint32>(content.GetBytes().size()));
    out.AddLe(childSize);
    out.AddBytes(content.GetBytes());
}

}

QStringList NVoxelWriter::GetSuffixes() const
{
    return { QStringLiteral("vox") };
}

QList<NPackSlot> NVoxelWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NModelInput::GetSlots();
    places.push_back({ DETAIL, NSlotKind::CHOICE, {}, false, { QStringLiteral("32"), QStringLiteral("64"), QStringLiteral("128"), QStringLiteral("256") }, QStringLiteral("64") });
    return places;
}

void NVoxelWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 150;
    constexpr size_t COLOR_COUNT = 255; // 0 means that nothing is there
    constexpr size_t PALETTE_SIZE = 256;
    const NModelInput model(job, input);
    const NCubes cubes(model, std::clamp(job.values.value(DETAIL).toInt(), 1, MAX_SIDE));
    std::vector<quint8> pixels;
    quint32 count = 0;
    for(const std::array<quint8, NPngImage::PIXEL_SIZE>& cell : cubes.GetCells())
    {
        if(cell.back() != 0)
        {
            pixels.insert(pixels.end(), cell.begin(), cell.end());
            count++;
        }
    }
    if(count == 0)
    {
        ThrowUnsupported(model.GetMeshes().front().name); // only lines
    }
    NColorTable colors = NColorTable::Choose(pixels, COLOR_COUNT);
    const NCell& size = cubes.GetSize();
    NByteBuilder sizes;
    for(const int side : size)
    {
        sizes.AddLe(static_cast<quint32>(side));
    }
    NByteBuilder places;
    places.AddLe(count);
    for(size_t index = 0; index < cubes.GetCells().size(); index++)
    {
        const std::array<quint8, NPngImage::PIXEL_SIZE>& cell = cubes.GetCells()[index];
        if(cell.back() != 0)
        {
            const size_t width = static_cast<size_t>(size[0]);
            const size_t depth = static_cast<size_t>(size[1]);
            places.AddU8(static_cast<quint8>(index % width));
            places.AddU8(static_cast<quint8>(index / width % depth));
            places.AddU8(static_cast<quint8>(index / width / depth));
            places.AddU8(static_cast<quint8>(colors.Find({ cell[0], cell[1], cell[2] }) + 1));
        }
    }
    NByteBuilder palette;
    for(size_t number = 0; number < PALETTE_SIZE; number++)
    {
        palette.AddBytes(number < colors.GetColors().size() ? colors.GetColors()[number] : NColorTable::NColor{});
        palette.AddU8(OPAQUE_VALUE);
    }
    NByteBuilder chunks;
    AddChunk(chunks, "SIZE", sizes);
    AddChunk(chunks, "XYZI", places);
    AddChunk(chunks, "RGBA", palette);
    NByteBuilder file;
    file.AddBytes(QByteArrayLiteral("VOX "));
    file.AddLe(VERSION);
    AddChunk(file, "MAIN", {}, static_cast<quint32>(chunks.GetBytes().size()));
    file.AddBytes(chunks.GetBytes());
    out.Write(file.GetBytes());
}

}
