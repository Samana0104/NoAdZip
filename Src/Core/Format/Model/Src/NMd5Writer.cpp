#include "NMd5Writer.h"

#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

QStringList NMd5Writer::GetSuffixes() const
{
    return { QStringLiteral("md5mesh") };
}

void NMd5Writer::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    const auto toText = [](size_t number)
    {
        return QByteArray::number(static_cast<qulonglong>(number));
    };
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    const std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    QByteArray text = "MD5Version 10\ncommandline \"\"\n\nnumJoints 1\nnumMeshes " + toText(parts.size()) + "\n\njoints {\n\t\"origin\"\t-1 ( 0 0 0 ) ( 0 0 0 )\n}\n";
    for(const auto& [name, part] : parts)
    {
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const QString image = NModelInput::GetImageName(material, images);
        const std::vector<std::array<float, 2>> coords = NModelText::TurnCoords(part.coords);
        text += "\nmesh {\n\tshader " + NModelText::Quote(image.isEmpty() ? material.name : image) + "\n\n\tnumverts " + toText(part.points.size()) + '\n';
        for(size_t point = 0; point < part.points.size(); point++)
        {
            text += "\tvert " + toText(point) + " ( " + (coords.empty() ? QByteArrayLiteral("0.0 0.0") : NModelText::ToText(coords[point])) + " ) " + toText(point) + " 1\n";
        }
        text += "\n\tnumtris " + toText(part.triangles.size() / CORNERS) + '\n';
        for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
        {
            // The faces turn the other way than in other programs.
            text += "\ttri " + toText(start / CORNERS) + ' ' + toText(part.triangles[start + 2]) + ' ' + toText(part.triangles[start + 1]) + ' ' + toText(part.triangles[start]) + '\n';
        }
        text += "\n\tnumweights " + toText(part.points.size()) + '\n';
        for(size_t point = 0; point < part.points.size(); point++)
        {
            text += "\tweight " + toText(point) + " 0 1 ( " + NModelText::ToText(part.points[point]) + " )\n";
        }
        text += "}\n";
    }
    out.Write(text);
}

}
