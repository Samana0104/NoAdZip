#include "NDirectXWriter.h"

#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;

[[nodiscard]] QByteArray MakeNumber(size_t number)
{
    return QByteArray::number(static_cast<qulonglong>(number));
}

// Lists have commas between the items, and a semicolon behind each number.
template <size_t SIZE>
[[nodiscard]] QByteArray MakeList(const std::vector<std::array<float, SIZE>>& vectors)
{
    const QByteArray text = "   " + MakeNumber(vectors.size()) + ";\n   " + NModelText::ToList(vectors, ",\n   ", {}, ";", ";") + ";\n";
    return text;
}

[[nodiscard]] QByteArray MakeFaces(const std::vector<quint32>& triangles)
{
    QByteArray text = "   " + MakeNumber(triangles.size() / CORNERS) + ";\n   ";
    for(size_t start = 0; start < triangles.size(); start += CORNERS)
    {
        text += start > 0 ? ",\n   " : "";
        text += "3;" + QByteArray::number(triangles[start]) + ',' + QByteArray::number(triangles[start + 1]) + ',' + QByteArray::number(triangles[start + 2]) + ';';
    }
    text += ";\n";
    return text;
}

[[nodiscard]] QByteArray MakeMesh(const NModelInput::NPart& part, const QByteArray& material)
{
    QByteArray text = "  Mesh {\n" + MakeList(part.points) + MakeFaces(part.triangles);
    if(!part.normals.empty())
    {
        text += "   MeshNormals {\n" + MakeList(part.normals) + MakeFaces(part.triangles) + "   }\n";
    }
    if(!part.coords.empty())
    {
        text += "   MeshTextureCoords {\n" + MakeList(NModelText::TurnCoords(part.coords)) + "   }\n";
    }
    if(!part.colors.empty())
    {
        text += "   MeshVertexColors {\n   " + MakeNumber(part.colors.size()) + ";\n";
        for(size_t point = 0; point < part.colors.size(); point++)
        {
            text += "   " + MakeNumber(point) + ';' + NModelText::ToList(std::vector{ part.colors[point] }, {}, {}, ";", ";") + "1.0;;" + (point + 1 < part.colors.size() ? ",\n" : ";\n");
        }
        text += "   }\n";
    }
    // One material, which all faces use
    text += "   MeshMaterialList {\n   1;\n   1;\n   0;;\n   {" + material + "}\n   }\n  }\n";
    return text;
}

}

QStringList NDirectXWriter::GetSuffixes() const
{
    return { QStringLiteral("x") };
}

void NDirectXWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input, true);
    const QStringList images = model.WriteImages(out);
    QByteArray text = QByteArrayLiteral("xof 0303txt 0032\n\n");
    NModelNames unique;
    std::vector<QByteArray> names;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        const std::array<float, 3> color = NModelText::ToFloats(material.color);
        const QString image = NModelInput::GetImageName(material, images);
        names.push_back(unique.Add(material.name));
        text += "Material " + names.back() + " {\n " + NModelText::ToList(std::vector{ std::array{ color[0], color[1], color[2], static_cast<float>(material.alpha) } }, {}, {}, ";;", ";");
        text += "\n 0.0;\n 0.0;0.0;0.0;;\n 0.0;0.0;0.0;;\n";
        text += image.isEmpty() ? QByteArray() : " TextureFilename {\n  " + NModelText::Quote(image) + ";\n }\n";
        text += "}\n\n";
    }
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        text += "Frame " + unique.Add(mesh.name) + " {\n FrameTransformMatrix {\n  1.0,0.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0,1.0;;\n }\n";
        for(const NModelInput::NPart& part : NModelInput::MakeParts(mesh.shape))
        {
            text += MakeMesh(part, names[model.GetMaterialNumber(part.material)]);
        }
        text += "}\n\n";
    }
    out.Write(text);
}

}
