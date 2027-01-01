#include "NBlitzWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 NONE = 0xFFFFFFFF;

[[nodiscard]] QByteArray MakeChunk(const char* id, const QByteArray& data)
{
    NByteBuilder chunk;
    chunk.AddBytes(QByteArray(id));
    chunk.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(data.size())));
    chunk.AddBytes(data);
    return QByteArray(chunk.GetBytes());
}

[[nodiscard]] QByteArray MakeNode(const QString& name, const QByteArray& content)
{
    constexpr std::array<float, 10> NO_CHANGE{ 0, 0, 0, 1, 1, 1, 1, 0, 0, 0 }; // place, scale, and direction
    NByteBuilder node;
    node.AddBytes(name.toUtf8() + '\0');
    node.AddFloats(NO_CHANGE);
    node.AddBytes(content);
    const QByteArray chunk = MakeChunk("NODE", QByteArray(node.GetBytes()));
    return chunk;
}

[[nodiscard]] QByteArray MakeMesh(const NModelInput::NPart& part, quint32 material)
{
    constexpr quint32 HAS_NORMAL = 1;
    constexpr quint32 HAS_COLOR = 2;
    NByteBuilder points;
    points.AddLe((part.normals.empty() ? 0 : HAS_NORMAL) | (part.colors.empty() ? 0 : HAS_COLOR));
    points.AddLe(quint32{ part.coords.empty() ? 0U : 1U }); // sets of coordinates, and their size
    points.AddLe(quint32{ part.coords.empty() ? 0U : 2U });
    for(size_t point = 0; point < part.points.size(); point++)
    {
        points.AddFloats(part.points[point]);
        if(!part.normals.empty())
        {
            points.AddFloats(part.normals[point]);
        }
        if(!part.colors.empty())
        {
            points.AddFloats(part.colors[point]);
            points.AddFloats(std::array{ 1.0F });
        }
        if(!part.coords.empty())
        {
            points.AddFloats(std::array{ part.coords[point][0], 1 - part.coords[point][1] });
        }
    }
    NByteBuilder triangles;
    triangles.AddLe(material);
    for(const quint32 corner : part.triangles)
    {
        triangles.AddLe(corner);
    }
    NByteBuilder mesh;
    mesh.AddLe(NONE); // The triangles know their material.
    mesh.AddBytes(MakeChunk("VRTS", QByteArray(points.GetBytes())));
    mesh.AddBytes(MakeChunk("TRIS", QByteArray(triangles.GetBytes())));
    const QByteArray chunk = MakeChunk("MESH", QByteArray(mesh.GetBytes()));
    return chunk;
}

}

QStringList NBlitzWriter::GetSuffixes() const
{
    return { QStringLiteral("b3d") };
}

void NBlitzWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 1;
    constexpr quint32 HAS_COLOR = 1;
    constexpr quint32 MULTIPLY = 2;
    constexpr quint32 BLEND = 1;
    constexpr quint32 TWO_SIDES = 16;
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    NByteBuilder textures;
    for(const QString& image : images)
    {
        textures.AddBytes(image.toUtf8() + '\0');
        textures.AddLe(HAS_COLOR);
        textures.AddLe(MULTIPLY);
        textures.AddFloats(std::array{ 0.0F, 0.0F, 1.0F, 1.0F, 0.0F }); // place, scale, and angle
    }
    NByteBuilder materials;
    materials.AddLe(quint32{ 1 }); // textures for each
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        materials.AddBytes(material.name.toUtf8() + '\0');
        materials.AddFloats(NModelText::ToFloats(material.color));
        materials.AddFloats(std::array{ static_cast<float>(material.alpha), 0.0F });
        materials.AddLe(BLEND);
        materials.AddLe(TWO_SIDES);
        materials.AddLe(material.image == NModelInput::NONE ? NONE : static_cast<quint32>(material.image));
    }
    QByteArray nodes;
    for(const auto& [name, part] : model.MakeAllParts())
    {
        nodes += MakeNode(name, MakeMesh(part, static_cast<quint32>(model.GetMaterialNumber(part.material))));
    }
    NByteBuilder data;
    data.AddLe(VERSION);
    data.AddBytes(images.isEmpty() ? QByteArray() : MakeChunk("TEXS", QByteArray(textures.GetBytes())));
    data.AddBytes(MakeChunk("BRUS", QByteArray(materials.GetBytes())));
    data.AddBytes(MakeNode(QStringLiteral("root"), nodes));
    const QByteArray file = MakeChunk("BB3D", QByteArray(data.GetBytes()));
    out.Write(file);
}

}
