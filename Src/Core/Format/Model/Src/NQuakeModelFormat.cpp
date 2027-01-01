#include "NQuakeModelFormat.h"

#include <QFile>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView FIRST_MAGIC("IDPO\x06\0\0\0", 8);
constexpr QByteArrayView SECOND_MAGIC("IDP2\x08\0\0\0", 8);
constexpr QByteArrayView THIRD_MAGIC("IDP3\x0F\0\0\0", 8);
constexpr size_t CORNERS = 3;
constexpr quint64 PACKED_POINT_SIZE = 4; // three bytes for the place, and one for the direction
constexpr quint64 NAME_SIZE = 16;

using NVector = std::array<float, 3>;

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

[[nodiscard]] NVector ReadVector(NByteParser& parser)
{
    return { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
}

[[nodiscard]] QString ReadText(NByteParser& parser, quint64 size)
{
    const QString text = NNameDecoder::Decode(NGamePack::ReadName(parser, size));
    return text;
}

// The angles are only known to 1/256 of a turn. Without the digits that mean nothing, every system writes the same.
[[nodiscard]] float Shorten(double value)
{
    constexpr double STEPS = 1'000'000;
    const double rounded = std::round(value * STEPS) / STEPS + 0.0; // turns -0 into 0
    return static_cast<float>(rounded);
}

// Everything except for the places of the points, which are different in each step
using NShapePtr = std::shared_ptr<const NModelMesh>;

// Points of a step: one byte for each axis
[[nodiscard]] NModelMeshPtr LoadStep(const NModelMesh& shape, const NFileReader& file, const NExtent& points, const NVector& scale, const NVector& origin)
{
    auto mesh = std::make_shared<NModelMesh>(shape);
    NByteParser parser(file.ReadBlock(points.offset, points.size));
    while(parser.GetLeft() >= PACKED_POINT_SIZE)
    {
        NVector point{};
        for(size_t axis = 0; axis < point.size(); axis++)
        {
            point[axis] = static_cast<float>(parser.ReadU8()) * scale[axis] + origin[axis];
        }
        parser.Skip(1); // shortcut: the direction is left out, until the table of Quake is needed
        mesh->points.push_back(point);
    }
    return mesh;
}

// The faces turn the other way than in other programs.
void AddFace(NModelMesh& mesh, const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
{
    mesh.corners.insert(mesh.corners.end(), corners.rbegin(), corners.rend());
    mesh.EndFace(material);
}

class NQuakeModelReader final
{
public:
    explicit NQuakeModelReader(const NFileReaderPtr& file)
        : file(file)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        const QByteArray magic = this->file->Peek(0, FIRST_MAGIC.size());
        if(magic == FIRST_MAGIC)
        {
            ReadFirst();
        }
        else if(magic == SECOND_MAGIC)
        {
            ReadSecond();
        }
        else
        {
            ReadThird();
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    void AddSkin(quint32 width, quint32 height, const QByteArray& indices)
    {
        QFile paletteFile(QStringLiteral(":/Res/Data/quake.bin"));
        const QByteArray palette = paletteFile.open(QIODevice::ReadOnly) ? paletteFile.readAll() : QByteArray();
        constexpr qsizetype COLOR_SIZE = 3;
        std::vector<quint8> pixels;
        pixels.reserve(static_cast<size_t>(indices.size()) * NPngImage::PIXEL_SIZE);
        for(const char index : indices)
        {
            const QByteArray color = palette.mid(static_cast<quint8>(index) * COLOR_SIZE, COLOR_SIZE);
            pixels.insert(pixels.end(), color.begin(), color.end());
            pixels.push_back(std::numeric_limits<quint8>::max());
        }
        const QString path = this->files.AddTexture(QStringLiteral("skin-%1.png").arg(this->files.GetMaterialCount() + 1), this->file, NPngImage::Make(width, height, pixels));
        NModelMaterial material;
        material.name = QStringLiteral("skin-%1").arg(this->files.GetMaterialCount() + 1);
        material.color = { 1, 1, 1 };
        material.texture = path;
        this->files.AddMaterial(std::move(material));
    }

    void AddStep(const QString& name, const NShapePtr& shape, const NExtent& points, const NVector& scale, const NVector& origin)
    {
        this->files.AddMesh(name, [file = this->file, shape, points, scale, origin]
                            {
                                NModelMeshPtr mesh = LoadStep(*shape, *file, points, scale, origin);
                                return mesh;
                            });
    }

    void ReadFirst()
    {
        constexpr quint32 MAX_COUNT = 1'000'000;
        constexpr quint32 MAX_SIDE = 16384;
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(FIRST_MAGIC.size());
        const NVector scale = ReadVector(parser);
        const NVector origin = ReadVector(parser);
        parser.Skip(sizeof(float) + sizeof(NVector)); // radius and eyes
        const quint32 skinCount = parser.ReadLe32();
        const quint32 width = parser.ReadLe32();
        const quint32 height = parser.ReadLe32();
        const quint32 pointCount = parser.ReadLe32();
        const quint32 faceCount = parser.ReadLe32();
        const quint32 frameCount = parser.ReadLe32();
        parser.Skip(sizeof(quint32) * 3); // how to play it, flags, and size
        if(width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE || skinCount > MAX_COUNT || pointCount > MAX_COUNT || faceCount > MAX_COUNT || frameCount > MAX_COUNT)
        {
            ThrowDamaged();
        }
        for(quint32 skin = 0; skin < skinCount; skin++)
        {
            const bool isGroup = parser.ReadLe32() != 0;
            const quint32 count = isGroup ? parser.ReadLe32() : 1;
            parser.Skip(isGroup ? quint64{ count } * sizeof(float) : 0); // times
            for(quint32 number = 0; number < count; number++)
            {
                AddSkin(width, height, parser.ReadBytes(quint64{ width } * height));
            }
        }

        struct NCoord
        {
            bool isOnSeam = false;
            float across = 0;
            float down = 0;
        };
        NGamePack::CheckCount(pointCount, sizeof(quint32) * CORNERS, parser.GetLeft());
        std::vector<NCoord> coords(pointCount);
        for(NCoord& coord : coords)
        {
            coord.isOnSeam = parser.ReadLe32() != 0;
            coord.across = static_cast<float>(static_cast<qint32>(parser.ReadLe32())) + 0.5F; // the middle of the pixel
            coord.down = static_cast<float>(static_cast<qint32>(parser.ReadLe32())) + 0.5F;
        }
        auto shape = std::make_shared<NModelMesh>();
        for(quint32 face = 0; face < faceCount; face++)
        {
            const bool isFront = parser.ReadLe32() != 0;
            std::array<NModelMesh::NCorner, CORNERS> corners;
            for(NModelMesh::NCorner& corner : corners)
            {
                corner.point = parser.ReadLe32();
                if(corner.point >= pointCount)
                {
                    ThrowDamaged();
                }
                const NCoord& coord = coords[corner.point];
                // The back half of the picture belongs to the back of the model.
                const float across = coord.across + (coord.isOnSeam && !isFront ? static_cast<float>(width) / 2 : 0);
                corner.coord = static_cast<quint32>(shape->coords.size());
                shape->coords.push_back({ across / static_cast<float>(width), 1 - coord.down / static_cast<float>(height) });
            }
            AddFace(*shape, corners, 0);
        }
        for(quint32 frame = 0; frame < frameCount; frame++)
        {
            const bool isGroup = parser.ReadLe32() != 0;
            quint32 count = 1;
            if(isGroup)
            {
                count = parser.ReadLe32();
                parser.Skip(PACKED_POINT_SIZE * 2 + quint64{ count } * sizeof(float)); // the box and times
            }
            for(quint32 number = 0; number < count; number++)
            {
                parser.Skip(PACKED_POINT_SIZE * 2); // the box
                const QString name = ReadText(parser, NAME_SIZE);
                const NExtent points{ parser.GetPos(), pointCount * PACKED_POINT_SIZE };
                parser.Skip(points.size);
                AddStep(name, shape, points, scale, origin);
            }
        }
    }

    void ReadSecond()
    {
        constexpr quint64 SKIN_NAME_SIZE = 64;
        constexpr quint64 STEP_HEAD_SIZE = sizeof(NVector) * 2 + NAME_SIZE;
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(SECOND_MAGIC.size());
        const quint32 width = parser.ReadLe32();
        const quint32 height = parser.ReadLe32();
        const quint32 stepSize = parser.ReadLe32();
        const quint32 skinCount = parser.ReadLe32();
        const quint32 pointCount = parser.ReadLe32();
        const quint32 coordCount = parser.ReadLe32();
        const quint32 faceCount = parser.ReadLe32();
        parser.Skip(sizeof(quint32)); // commands for the graphics card
        const quint32 stepCount = parser.ReadLe32();
        const quint32 skinStart = parser.ReadLe32();
        const quint32 coordStart = parser.ReadLe32();
        const quint32 faceStart = parser.ReadLe32();
        const quint32 stepStart = parser.ReadLe32();
        if(width == 0 || height == 0 || quint64{ stepSize } < STEP_HEAD_SIZE + pointCount * PACKED_POINT_SIZE)
        {
            ThrowDamaged();
        }
        NGamePack::CheckCount(skinCount, SKIN_NAME_SIZE, this->file->GetSize());
        parser.Seek(skinStart);
        for(quint32 skin = 0; skin < skinCount; skin++)
        {
            NModelMaterial material;
            material.texture = ReadText(parser, SKIN_NAME_SIZE).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
            material.name = material.texture.section(QLatin1Char('.'), 0, 0);
            this->files.AddMaterial(std::move(material));
        }

        auto shape = std::make_shared<NModelMesh>();
        parser.Seek(coordStart);
        NGamePack::CheckCount(coordCount, sizeof(quint16) * 2, parser.GetLeft());
        for(quint32 coord = 0; coord < coordCount; coord++)
        {
            const float across = static_cast<qint16>(parser.ReadLe16());
            const float down = static_cast<qint16>(parser.ReadLe16());
            shape->coords.push_back({ across / static_cast<float>(width), 1 - down / static_cast<float>(height) });
        }
        parser.Seek(faceStart);
        NGamePack::CheckCount(faceCount, sizeof(quint16) * CORNERS * 2, parser.GetLeft());
        for(quint32 face = 0; face < faceCount; face++)
        {
            std::array<NModelMesh::NCorner, CORNERS> corners;
            for(NModelMesh::NCorner& corner : corners)
            {
                corner.point = parser.ReadLe16();
            }
            for(NModelMesh::NCorner& corner : corners)
            {
                corner.coord = parser.ReadLe16();
            }
            AddFace(*shape, corners, 0);
        }
        parser.Seek(stepStart);
        for(quint32 step = 0; step < stepCount; step++)
        {
            const quint64 start = parser.GetPos();
            const NVector scale = ReadVector(parser);
            const NVector origin = ReadVector(parser);
            const QString name = ReadText(parser, NAME_SIZE);
            AddStep(name, shape, { parser.GetPos(), pointCount * PACKED_POINT_SIZE }, scale, origin);
            parser.Seek(start);
            parser.Skip(stepSize);
        }
    }

    // A part of a model of Quake 3. All parts have the same steps.
    struct NSurface
    {
        std::shared_ptr<NModelMesh> shape = std::make_shared<NModelMesh>();
        quint32 pointCount = 0;
        quint64 points = 0;
    };

    [[nodiscard]] static NModelMeshPtr LoadSurfaces(const NFileReader& file, const std::vector<NSurface>& surfaces, quint32 step)
    {
        constexpr float SCALE = 1.0F / 64;
        constexpr double CIRCLE = 2 * std::numbers::pi / 255;
        constexpr quint64 POINT_SIZE = 8;
        auto mesh = std::make_shared<NModelMesh>();
        for(const NSurface& surface : surfaces)
        {
            const quint32 pointStart = static_cast<quint32>(mesh->points.size());
            mesh->coords.insert(mesh->coords.end(), surface.shape->coords.begin(), surface.shape->coords.end());
            NByteParser parser(file.ReadBlock(surface.points + quint64{ step } * surface.pointCount * POINT_SIZE, surface.pointCount * POINT_SIZE));
            for(quint32 point = 0; point < surface.pointCount; point++)
            {
                NVector place{};
                for(float& axis : place)
                {
                    axis = static_cast<float>(static_cast<qint16>(parser.ReadLe16())) * SCALE;
                }
                mesh->points.push_back(place);
                const double around = parser.ReadU8() * CIRCLE;
                const double up = parser.ReadU8() * CIRCLE;
                // The order is the other way around on purpose: the first byte is the angle from the top.
                mesh->normals.push_back({ Shorten(std::cos(up) * std::sin(around)), Shorten(std::sin(up) * std::sin(around)), Shorten(std::cos(around)) });
            }
            size_t start = 0;
            for(const NModelMesh::NFace& face : surface.shape->faces)
            {
                for(size_t index = start; index < face.end; index++)
                {
                    const quint32 point = surface.shape->corners[index].point + pointStart;
                    mesh->corners.push_back({ point, point, point });
                }
                start = face.end;
                mesh->EndFace(face.material);
            }
        }
        return mesh;
    }

    void ReadThird()
    {
        constexpr quint64 PATH_SIZE = 64;
        constexpr quint64 STEP_SIZE = 56;
        constexpr quint64 STEP_NAME_PLACE = 40;
        constexpr quint64 POINT_SIZE = 8;
        constexpr quint32 MAX_COUNT = 1'000'000;
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(THIRD_MAGIC.size() + PATH_SIZE + sizeof(quint32)); // name and flags
        const quint32 stepCount = parser.ReadLe32();
        parser.Skip(sizeof(quint32)); // tags
        const quint32 surfaceCount = parser.ReadLe32();
        parser.Skip(sizeof(quint32)); // skins
        const quint32 stepStart = parser.ReadLe32();
        parser.Skip(sizeof(quint32));
        quint64 surfaceStart = parser.ReadLe32();
        NGamePack::CheckCount(stepCount, STEP_SIZE, this->file->GetSize());

        auto surfaces = std::make_shared<std::vector<NSurface>>();
        for(quint32 number = 0; number < surfaceCount; number++)
        {
            parser.Seek(surfaceStart);
            parser.Skip(sizeof(quint32));
            NModelMaterial material;
            material.name = ReadText(parser, PATH_SIZE);
            parser.Skip(sizeof(quint32) * 2); // flags and steps
            const quint32 shaderCount = parser.ReadLe32();
            NSurface surface;
            surface.pointCount = parser.ReadLe32();
            const quint32 faceCount = parser.ReadLe32();
            const quint64 faceStart = surfaceStart + parser.ReadLe32();
            const quint64 shaderStart = surfaceStart + parser.ReadLe32();
            const quint64 coordStart = surfaceStart + parser.ReadLe32();
            surface.points = surfaceStart + parser.ReadLe32();
            const quint32 size = parser.ReadLe32();
            if(surface.pointCount > MAX_COUNT || faceCount > MAX_COUNT || size == 0)
            {
                ThrowDamaged();
            }
            NGamePack::CheckCount(surface.pointCount, POINT_SIZE, this->file->GetSize());
            if(shaderCount > 0)
            {
                parser.Seek(shaderStart);
                material.texture = ReadText(parser, PATH_SIZE);
            }
            const int materialNumber = this->files.AddMaterial(std::move(material));
            parser.Seek(coordStart);
            for(quint32 point = 0; point < surface.pointCount; point++)
            {
                const float across = ReadFloat(parser);
                surface.shape->coords.push_back({ across, 1 - ReadFloat(parser) });
            }
            parser.Seek(faceStart);
            NGamePack::CheckCount(faceCount, sizeof(quint32) * CORNERS, parser.GetLeft());
            for(quint32 face = 0; face < faceCount; face++)
            {
                std::array<NModelMesh::NCorner, CORNERS> corners;
                for(NModelMesh::NCorner& corner : corners)
                {
                    corner.point = parser.ReadLe32();
                    if(corner.point >= surface.pointCount)
                    {
                        ThrowDamaged();
                    }
                }
                AddFace(*surface.shape, corners, materialNumber);
            }
            surfaces->push_back(std::move(surface));
            surfaceStart += size;
        }
        for(quint32 step = 0; step < stepCount; step++)
        {
            parser.Seek(stepStart + step * STEP_SIZE + STEP_NAME_PLACE);
            const QString name = ReadText(parser, NAME_SIZE);
            this->files.AddMesh(QStringLiteral("%1-%2").arg(name.isEmpty() ? QStringLiteral("step") : name).arg(step + 1), [file = this->file, surfaces, step]
                                {
                                    NModelMeshPtr mesh = LoadSurfaces(*file, *surfaces, step);
                                    return mesh;
                                });
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
};

}

QStringList NQuakeModelFormat::GetSuffixes() const
{
    return { QStringLiteral("mdl"), QStringLiteral("md2"), QStringLiteral("md3") };
}

bool NQuakeModelFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(0, FIRST_MAGIC.size());
    const bool isMatch = magic == FIRST_MAGIC || magic == SECOND_MAGIC || magic == THIRD_MAGIC;
    return isMatch;
}

NArchiveReaderPtr NQuakeModelFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NQuakeModelReader(file).Read();
    return reader;
}

}
