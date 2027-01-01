#include "N3dStudioWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelNames.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

enum class NChunkKind : quint16
{
    VERSION = 0x0002,
    BYTE_COLOR = 0x0011,
    PERCENT = 0x0030,
    SCALE = 0x0100,
    SCENE = 0x3D3D,
    SCENE_VERSION = 0x3D3E,
    OBJECT = 0x4000,
    MESH = 0x4100,
    POINTS = 0x4110,
    FACES = 0x4120,
    FACE_MATERIAL = 0x4130,
    COORDS = 0x4140,
    SMOOTHING = 0x4150,
    MATRIX = 0x4160,
    MAIN = 0x4D4D,
    MATERIAL_NAME = 0xA000,
    MATERIAL_AMBIENT = 0xA010,
    MATERIAL_COLOR = 0xA020,
    MATERIAL_CLEAR = 0xA050,
    MATERIAL_TWO_SIDES = 0xA081,
    MATERIAL_TEXTURE = 0xA200,
    TEXTURE_PATH = 0xA300,
    MATERIAL = 0xAFFF,
    PROJECT = 0xC23D // instead of MAIN
};

[[nodiscard]] QByteArray MakeChunk(NChunkKind kind, const QByteArray& data)
{
    constexpr quint64 HEAD_SIZE = 6;
    NByteBuilder chunk;
    chunk.AddLe(static_cast<quint16>(kind));
    chunk.AddLe(NPackField::Fit<quint32>(HEAD_SIZE + static_cast<quint64>(data.size())));
    chunk.AddBytes(data);
    return QByteArray(chunk.GetBytes());
}

[[nodiscard]] QByteArray MakeChunk(NChunkKind kind, const NByteBuilder& data)
{
    const QByteArray chunk = MakeChunk(kind, QByteArray(data.GetBytes()));
    return chunk;
}

template <typename TNumber>
[[nodiscard]] QByteArray MakeNumber(NChunkKind kind, TNumber number)
{
    NByteBuilder data;
    data.AddLe(number);
    const QByteArray chunk = MakeChunk(kind, data);
    return chunk;
}

// With the zero byte at the end
[[nodiscard]] QByteArray EndText(const QByteArray& text)
{
    return text + '\0';
}

[[nodiscard]] QByteArray MakeMaterial(const NModelInput::NMaterial& material, const QByteArray& name, const QString& image)
{
    constexpr double WHITE = 255;
    constexpr double ALL = 100;
    NByteBuilder color;
    for(const double part : material.color)
    {
        color.AddU8(static_cast<quint8>(std::lround(part * WHITE)));
    }
    const QByteArray colorChunk = MakeChunk(NChunkKind::BYTE_COLOR, color);
    QByteArray data = MakeChunk(NChunkKind::MATERIAL_NAME, EndText(name));
    data += MakeChunk(NChunkKind::MATERIAL_AMBIENT, colorChunk) + MakeChunk(NChunkKind::MATERIAL_COLOR, colorChunk);
    data += MakeChunk(NChunkKind::MATERIAL_CLEAR, MakeNumber(NChunkKind::PERCENT, static_cast<quint16>(std::lround((1 - material.alpha) * ALL))));
    data += MakeChunk(NChunkKind::MATERIAL_TWO_SIDES, QByteArray());
    if(!image.isEmpty())
    {
        data += MakeChunk(NChunkKind::MATERIAL_TEXTURE, MakeNumber(NChunkKind::PERCENT, static_cast<quint16>(ALL)) + MakeChunk(NChunkKind::TEXTURE_PATH, EndText(image.toUtf8())));
    }
    const QByteArray chunk = MakeChunk(NChunkKind::MATERIAL, data);
    return chunk;
}

[[nodiscard]] QByteArray MakeObject(const NModelInput::NPart& part, const QByteArray& name, const QByteArray& material)
{
    constexpr size_t CORNERS = 3;
    constexpr quint16 ALL_EDGES = 7;
    constexpr quint32 FIRST_GROUP = 1;
    constexpr std::array<float, 12> NO_CHANGE{ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
    NByteBuilder points;
    points.AddLe(static_cast<quint16>(part.points.size()));
    for(const std::array<float, 3>& point : part.points)
    {
        points.AddFloats(point);
    }
    NByteBuilder coords;
    coords.AddLe(static_cast<quint16>(part.coords.size()));
    for(const std::array<float, 2>& coord : part.coords)
    {
        coords.AddFloats(coord);
    }
    const quint16 faceCount = static_cast<quint16>(part.triangles.size() / CORNERS);
    NByteBuilder faces;
    NByteBuilder used;
    NByteBuilder groups;
    faces.AddLe(faceCount);
    used.AddBytes(EndText(material));
    used.AddLe(faceCount);
    for(quint16 face = 0; face < faceCount; face++)
    {
        for(size_t corner = 0; corner < CORNERS; corner++)
        {
            faces.AddLe(static_cast<quint16>(part.triangles[face * CORNERS + corner]));
        }
        faces.AddLe(ALL_EDGES);
        used.AddLe(face);
        groups.AddLe(FIRST_GROUP);
    }
    NByteBuilder matrix;
    matrix.AddFloats(NO_CHANGE);
    QByteArray mesh = MakeChunk(NChunkKind::POINTS, points);
    mesh += part.coords.empty() ? QByteArray() : MakeChunk(NChunkKind::COORDS, coords);
    mesh += MakeChunk(NChunkKind::MATRIX, matrix);
    mesh += MakeChunk(NChunkKind::FACES, QByteArray(faces.GetBytes()) + MakeChunk(NChunkKind::FACE_MATERIAL, used) + MakeChunk(NChunkKind::SMOOTHING, groups));
    const QByteArray chunk = MakeChunk(NChunkKind::OBJECT, EndText(name) + MakeChunk(NChunkKind::MESH, mesh));
    return chunk;
}

}

QStringList N3dStudioWriter::GetSuffixes() const
{
    return { QStringLiteral("3ds"), QStringLiteral("prj") };
}

void N3dStudioWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 3;
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    QByteArray scene = MakeNumber(NChunkKind::SCENE_VERSION, VERSION);
    NModelNames unique(false);
    std::vector<QByteArray> materials;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        materials.push_back(unique.Add(material.name));
        scene += MakeMaterial(material, materials.back(), NModelInput::GetImageName(material, images));
    }
    scene += MakeNumber(NChunkKind::SCALE, std::bit_cast<quint32>(1.0F));
    NModelNames names(false);
    constexpr size_t MAX_COUNT = std::numeric_limits<quint16>::max();
    for(const auto& [name, part] : model.MakeAllParts({ .points = MAX_COUNT, .triangles = MAX_COUNT }))
    {
        scene += MakeObject(part, names.Add(name), materials[model.GetMaterialNumber(part.material)]);
    }
    const QByteArray file = MakeChunk(job.suffix == QLatin1StringView("prj") ? NChunkKind::PROJECT : NChunkKind::MAIN, MakeNumber(NChunkKind::VERSION, VERSION) + MakeChunk(NChunkKind::SCENE, scene));
    out.Write(file);
}

}
