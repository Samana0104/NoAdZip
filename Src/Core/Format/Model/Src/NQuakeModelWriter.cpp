#include "NQuakeModelWriter.h"

#include <QFile>
#include <QFileInfo>

#include "NByteBuilder.h"
#include "NColorTable.h"
#include "NHalfLifeModelBuilder.h"
#include "NModelSkin.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;
constexpr qsizetype NAME_SIZE = 16;
constexpr qsizetype PATH_SIZE = 64;
constexpr QLatin1StringView GAME{ "game" };
const QString HALF_LIFE = QStringLiteral("Half-Life");
const QString QUAKE = QStringLiteral("Quake");

using NVector = std::array<float, 3>;

struct NBounds
{
    NVector least{};
    NVector most{};

    void Add(const NVector& point)
    {
        for(size_t axis = 0; axis < point.size(); axis++)
        {
            this->least[axis] = std::min(this->least[axis], point[axis]);
            this->most[axis] = std::max(this->most[axis], point[axis]);
        }
    }

    [[nodiscard]] float GetRadius() const
    {
        const float radius = std::max(std::hypot(this->least[0], this->least[1], this->least[2]), std::hypot(this->most[0], this->most[1], this->most[2]));
        return radius;
    }
};

[[nodiscard]] NBounds FindBounds(const std::vector<NVector>& points)
{
    NBounds bounds{ points.front(), points.front() };
    for(const NVector& point : points)
    {
        bounds.Add(point);
    }
    return bounds;
}

// All meshes as one, with one picture. Points with several places in the picture are there several times if the game needs it.
struct NShape
{
    struct NCorner
    {
        quint32 point = 0;
        quint32 coord = 0;
    };

    std::vector<NVector> points;
    std::vector<quint8> directions;
    std::vector<std::array<int, 2>> coords; // in pixels
    std::vector<std::array<NCorner, CORNERS>> faces;
};

// Quake has a list of 162 directions. Only the ones along the axes are used here.
[[nodiscard]] quint8 FindDirection(const NVector& normal)
{
    constexpr std::array<std::array<quint8, 2>, 3> DIRECTIONS{ { { 52, 143 }, { 32, 104 }, { 5, 84 } } }; // forward and backward
    size_t best = 0;
    for(size_t axis = 1; axis < normal.size(); axis++)
    {
        best = std::abs(normal[axis]) > std::abs(normal[best]) ? axis : best;
    }
    return DIRECTIONS[best][normal[best] < 0 ? 1 : 0];
}

[[nodiscard]] NShape MakeShape(const NModelInput& model, const NModelSkin& skin, bool hasOwnCoords)
{
    NShape shape;
    std::map<std::array<int, 2>, quint32> coords;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        std::map<std::pair<quint32, std::array<int, 2>>, quint32> points;
        std::vector<NVector> sums(mesh.shape.points.size());
        const auto useFaces = [&mesh](const auto& use)
        {
            NModelInput::ForEachTriangle(mesh.shape, use);
        };
        useFaces([&mesh, &sums](const std::array<NModelMesh::NCorner, CORNERS>& corners, [[maybe_unused]] int material)
                 {
                     for(const NModelMesh::NCorner& corner : corners)
                     {
                         if(corner.normal < mesh.shape.normals.size())
                         {
                             std::ranges::transform(sums[corner.point], mesh.shape.normals[corner.normal], sums[corner.point].begin(), std::plus());
                         }
                     }
                 });
        useFaces([&](const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
                 {
                     const NModelSkin::NPlaces places = skin.MapFace(mesh.shape, corners, model.GetMaterialNumber(material));
                     std::array<NShape::NCorner, CORNERS> face;
                     for(size_t corner = 0; corner < CORNERS; corner++)
                     {
                         std::array<int, 2> pixel{ static_cast<int>(std::lround(places[corner][0])), static_cast<int>(std::lround(places[corner][1])) };
                         if(!hasOwnCoords) // the middle of a pixel counts
                         {
                             pixel = { std::min(static_cast<int>(places[corner][0]), static_cast<int>(skin.GetPixels().width) - 1), std::min(static_cast<int>(places[corner][1]), static_cast<int>(skin.GetPixels().height) - 1) };
                         }
                         const quint32 point = corners[corner].point;
                         const auto [place, isNew] = points.try_emplace({ point, hasOwnCoords ? std::array<int, 2>{} : pixel }, static_cast<quint32>(shape.points.size()));
                         if(isNew)
                         {
                             shape.points.push_back(mesh.shape.points[point]);
                             shape.directions.push_back(FindDirection(sums[point]));
                         }
                         if(isNew && !hasOwnCoords)
                         {
                             shape.coords.push_back(pixel);
                         }
                         face[corner] = { place->second, place->second };
                         if(hasOwnCoords)
                         {
                             const auto [coord, isNewCoord] = coords.try_emplace(pixel, static_cast<quint32>(shape.coords.size()));
                             if(isNewCoord)
                             {
                                 shape.coords.push_back(pixel);
                             }
                             face[corner].coord = coord->second;
                         }
                     }
                     // The faces turn the other way than in other programs.
                     std::ranges::reverse(face);
                     shape.faces.push_back(face);
                 });
    }
    if(shape.faces.empty())
    {
        ThrowUnsupported(model.GetMeshes().front().name); // only lines
    }
    return shape;
}

// One byte for each axis
struct NStep
{
    NBounds bounds;
    NVector scale{};
    NByteBuilder points;
};

[[nodiscard]] NStep MakeStep(const NShape& shape)
{
    constexpr float MAX_VALUE = 255;
    NStep step;
    step.bounds = FindBounds(shape.points);
    for(size_t axis = 0; axis < step.scale.size(); axis++)
    {
        step.scale[axis] = (step.bounds.most[axis] - step.bounds.least[axis]) / MAX_VALUE;
    }
    for(size_t point = 0; point < shape.points.size(); point++)
    {
        for(size_t axis = 0; axis < step.scale.size(); axis++)
        {
            const float value = step.scale[axis] > 0 ? (shape.points[point][axis] - step.bounds.least[axis]) / step.scale[axis] : 0;
            step.points.AddU8(static_cast<quint8>(std::lround(std::clamp(value, 0.0F, MAX_VALUE))));
        }
        step.points.AddU8(shape.directions[point]);
    }
    return step;
}

[[nodiscard]] std::vector<quint8> MakeFirst(const NModelInput& model)
{
    constexpr quint32 VERSION = 6;
    constexpr size_t OWN_COLORS = 224; // The ones behind them glow.
    constexpr qsizetype COLOR_SIZE = 3;
    constexpr quint32 LOWEST = 0;
    constexpr quint32 HIGHEST = 0x00FFFFFF; // the corners of the box, as packed points
    const NModelSkin skin(model);
    const NShape shape = MakeShape(model, skin, false);
    const NStep step = MakeStep(shape);
    const NPixels& pixels = skin.GetPixels();
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("IDPO"));
    out.AddLe(VERSION);
    out.AddFloats(step.scale);
    out.AddFloats(step.bounds.least);
    out.AddFloats(std::array{ step.bounds.GetRadius(), 0.0F, 0.0F, 0.0F }); // and the eyes
    for(const quint32 number : { 1U, pixels.width, pixels.height, static_cast<quint32>(shape.points.size()), static_cast<quint32>(shape.faces.size()), 1U, 0U, 0U })
    {
        out.AddLe(number); // counts, how to play it, and flags
    }
    out.AddFloats(std::array{ 1.0F }); // the size of a face

    QFile paletteFile(QStringLiteral(":/Res/Data/quake.bin"));
    const QByteArray palette = paletteFile.open(QIODevice::ReadOnly) ? paletteFile.readAll() : QByteArray();
    std::vector<NColorTable::NColor> colors;
    for(qsizetype place = 0; place + COLOR_SIZE <= palette.size() && colors.size() < OWN_COLORS; place += COLOR_SIZE)
    {
        colors.push_back({ static_cast<quint8>(palette[place]), static_cast<quint8>(palette[place + 1]), static_cast<quint8>(palette[place + 2]) });
    }
    NColorTable table(std::move(colors));
    out.AddLe(quint32{ 0 }); // a single picture
    for(size_t pixel = 0; pixel < pixels.data.size(); pixel += NPngImage::PIXEL_SIZE)
    {
        out.AddU8(table.Find({ pixels.data[pixel], pixels.data[pixel + 1], pixels.data[pixel + 2] }));
    }
    for(const std::array<int, 2>& coord : shape.coords)
    {
        out.AddLe(quint32{ 0 }); // not on the seam
        out.AddLe(static_cast<quint32>(coord[0]));
        out.AddLe(static_cast<quint32>(coord[1]));
    }
    for(const std::array<NShape::NCorner, CORNERS>& face : shape.faces)
    {
        out.AddLe(quint32{ 1 }); // on the front
        for(const NShape::NCorner& corner : face)
        {
            out.AddLe(corner.point);
        }
    }
    out.AddLe(quint32{ 0 }); // a single step
    out.AddLe(LOWEST);
    out.AddLe(HIGHEST);
    out.AddBytes(NPackField::Pad(QByteArrayLiteral("frame1"), NAME_SIZE));
    out.AddBytes(step.points.GetBytes());
    return out.GetBytes();
}

[[nodiscard]] QByteArray MakePath(const QString& name)
{
    const QByteArray path = name.toUtf8();
    if(path.size() >= PATH_SIZE)
    {
        ThrowUnsupported(name);
    }
    const QByteArray field = NPackField::Pad(path, PATH_SIZE);
    return field;
}

[[nodiscard]] std::vector<quint8> MakeSecond(const NModelInput& model, NFileWriter& out)
{
    constexpr quint32 VERSION = 8;
    constexpr quint32 HEADER_SIZE = 68;
    const NModelSkin skin(model);
    const NPixels& pixels = skin.GetPixels();
    const NShape shape = MakeShape(model, skin, true);
    const NStep step = MakeStep(shape);
    static_cast<void>(NPackField::Fit<quint16>(shape.points.size()));
    static_cast<void>(NPackField::Fit<quint16>(shape.coords.size()));
    static_cast<void>(NPackField::Fit<quint16>(quint64{ std::max(pixels.width, pixels.height) } * 2)); // coordinates have a sign
    NFileWriter& picture = out.AddNeighbor(QStringLiteral("png"));
    picture.Write(NPngImage::Make(pixels.width, pixels.height, pixels.data));

    NByteBuilder skins;
    skins.AddBytes(MakePath(QFileInfo(picture.GetPath()).fileName()));
    NByteBuilder coords;
    for(const std::array<int, 2>& coord : shape.coords)
    {
        coords.AddLe(static_cast<quint16>(coord[0]));
        coords.AddLe(static_cast<quint16>(coord[1]));
    }
    NByteBuilder faces;
    NByteBuilder commands; // the same faces, for the graphics card
    for(const std::array<NShape::NCorner, CORNERS>& face : shape.faces)
    {
        commands.AddLe(static_cast<quint32>(CORNERS));
        for(const NShape::NCorner& corner : face)
        {
            faces.AddLe(static_cast<quint16>(corner.point));
            const std::array<int, 2>& coord = shape.coords[corner.coord];
            commands.AddFloats(std::array{ static_cast<float>(coord[0]) / static_cast<float>(pixels.width), static_cast<float>(coord[1]) / static_cast<float>(pixels.height) });
            commands.AddLe(corner.point);
        }
        for(const NShape::NCorner& corner : face)
        {
            faces.AddLe(static_cast<quint16>(corner.coord));
        }
    }
    commands.AddLe(quint32{ 0 });
    NByteBuilder steps;
    steps.AddFloats(step.scale);
    steps.AddFloats(step.bounds.least);
    steps.AddBytes(NPackField::Pad(QByteArrayLiteral("frame1"), NAME_SIZE));
    steps.AddBytes(step.points.GetBytes());

    NByteBuilder file;
    file.AddBytes(QByteArrayLiteral("IDP2"));
    for(const quint32 number : { VERSION, pixels.width, pixels.height, static_cast<quint32>(steps.GetBytes().size()), 1U, static_cast<quint32>(shape.points.size()), static_cast<quint32>(shape.coords.size()), static_cast<quint32>(shape.faces.size()), static_cast<quint32>(commands.GetBytes().size() / sizeof(quint32)), 1U })
    {
        file.AddLe(number);
    }
    const std::array<const NByteBuilder*, 5> lists{ &skins, &coords, &faces, &steps, &commands };
    quint64 pos = HEADER_SIZE;
    for(const NByteBuilder* const list : lists)
    {
        file.AddLe(NPackField::Fit<quint32>(pos));
        pos += list->GetBytes().size();
    }
    file.AddLe(NPackField::Fit<quint32>(pos));
    for(const NByteBuilder* const list : lists)
    {
        file.AddBytes(list->GetBytes());
    }
    return file.GetBytes();
}

[[nodiscard]] NByteBuilder MakeSurface(const NModelInput::NPart& part, const QByteArray& name, const QByteArray& path)
{
    constexpr float SCALE = 64;
    constexpr quint32 HEADER_SIZE = 108;
    constexpr quint32 FACE_SIZE = sizeof(quint32) * CORNERS;
    constexpr quint32 SHADER_SIZE = PATH_SIZE + sizeof(quint32);
    constexpr quint32 COORD_SIZE = sizeof(float) * 2;
    constexpr quint32 POINT_SIZE = 8;
    const quint32 pointCount = static_cast<quint32>(part.points.size());
    const quint32 faceCount = static_cast<quint32>(part.triangles.size() / CORNERS);
    const quint32 shaderStart = HEADER_SIZE + faceCount * FACE_SIZE;
    const quint32 coordStart = shaderStart + SHADER_SIZE;
    const quint32 pointStart = coordStart + pointCount * COORD_SIZE;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("IDP3"));
    out.AddBytes(name);
    for(const quint32 number : { 0U, 1U, 1U, pointCount, faceCount, HEADER_SIZE, shaderStart, coordStart, pointStart, pointStart + pointCount * POINT_SIZE })
    {
        out.AddLe(number); // flags, steps, pictures, and where the lists are
    }
    for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
    {
        // The faces turn the other way than in other programs.
        for(size_t left = CORNERS; left > 0; left--)
        {
            out.AddLe(part.triangles[start + left - 1]);
        }
    }
    out.AddBytes(path);
    out.AddLe(quint32{ 0 });
    for(size_t point = 0; point < part.points.size(); point++)
    {
        out.AddFloats(part.coords.empty() ? std::array<float, 2>{} : std::array{ part.coords[point][0], 1 - part.coords[point][1] });
    }
    for(size_t point = 0; point < part.points.size(); point++)
    {
        for(const float value : part.points[point])
        {
            const float scaled = std::round(value * SCALE);
            if(!(std::abs(scaled) <= std::numeric_limits<qint16>::max()))
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE); // more than 512 units from the middle
            }
            out.AddLe(static_cast<quint16>(static_cast<qint16>(scaled)));
        }
        const auto addAngle = [&out](double angle)
        {
            constexpr double CIRCLE = 2 * std::numbers::pi;
            constexpr double STEPS = 255;
            out.AddU8(static_cast<quint8>(std::lround((angle < 0 ? angle + CIRCLE : angle) / CIRCLE * STEPS)));
        };
        const NVector& normal = part.normals[point];
        addAngle(std::acos(std::clamp(double{ normal[2] }, -1.0, 1.0)));
        addAngle(std::atan2(double{ normal[1] }, double{ normal[0] }));
    }
    return out;
}

[[nodiscard]] std::vector<quint8> MakeThird(const NModelInput& model, NFileWriter& out)
{
    constexpr quint32 VERSION = 15;
    constexpr quint32 HEADER_SIZE = 108;
    constexpr quint32 STEP_SIZE = 56;
    constexpr size_t MAX_POINTS = 4096;
    constexpr size_t MAX_FACES = 8192;
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts({ .points = MAX_POINTS, .triangles = MAX_FACES });
    NBounds bounds{ parts.front().second.points.front(), parts.front().second.points.front() };
    NByteBuilder surfaces;
    for(auto& [name, part] : parts)
    {
        part.MakeNormals();
        for(const NVector& point : part.points)
        {
            bounds.Add(point);
        }
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const QString image = NModelInput::GetImageName(material, images);
        surfaces.AddBytes(MakeSurface(part, MakePath(name), MakePath(image.isEmpty() ? material.name : image)).GetBytes());
    }
    NByteBuilder file;
    file.AddBytes(QByteArrayLiteral("IDP3"));
    file.AddLe(VERSION);
    file.AddBytes(MakePath(QStringLiteral("model")));
    for(const quint32 number : { 0U, 1U, 0U, static_cast<quint32>(parts.size()), 0U, HEADER_SIZE, HEADER_SIZE + STEP_SIZE, HEADER_SIZE + STEP_SIZE, NPackField::Fit<quint32>(HEADER_SIZE + STEP_SIZE + surfaces.GetBytes().size()) })
    {
        file.AddLe(number); // flags, steps, tags, surfaces, skins, and where the lists are
    }
    file.AddFloats(bounds.least);
    file.AddFloats(bounds.most);
    file.AddFloats(std::array{ 0.0F, 0.0F, 0.0F, bounds.GetRadius() });
    file.AddBytes(NPackField::Pad(QByteArrayLiteral("frame1"), NAME_SIZE));
    file.AddBytes(surfaces.GetBytes());
    return file.GetBytes();
}

}

QStringList NQuakeModelWriter::GetSuffixes() const
{
    return { QStringLiteral("mdl"), QStringLiteral("md2"), QStringLiteral("md3") };
}

QList<NPackSlot> NQuakeModelWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places = NModelInput::GetSlots();
    if(suffix == QLatin1StringView("mdl"))
    {
        places.push_back({ GAME, NSlotKind::CHOICE, {}, false, { HALF_LIFE, QUAKE }, HALF_LIFE });
    }
    return places;
}

void NQuakeModelWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    std::vector<quint8> data;
    if(job.suffix == QLatin1StringView("md2"))
    {
        data = MakeSecond(model, out);
    }
    else if(job.suffix == QLatin1StringView("md3"))
    {
        data = MakeThird(model, out);
    }
    else if(job.values.value(GAME) == QUAKE)
    {
        data = MakeFirst(model);
    }
    else
    {
        data = NHalfLifeModelBuilder::Make(model);
    }
    out.Write(data);
}

}
