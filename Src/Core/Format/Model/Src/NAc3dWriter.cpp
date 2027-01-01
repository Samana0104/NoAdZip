#include "NAc3dWriter.h"

#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

QStringList NAc3dWriter::GetSuffixes() const
{
    return { QStringLiteral("ac"), QStringLiteral("acc") };
}

void NAc3dWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    QByteArray text = QByteArrayLiteral("AC3Db\n");
    for(const NModelInput::NMaterial& material : materials)
    {
        const QByteArray color = NModelText::ToText(NModelText::ToFloats(material.color));
        text += "MATERIAL " + NModelText::Quote(material.name) + " rgb " + color + "  amb " + color + "  emis 0 0 0  spec 0 0 0  shi 0  trans " + NModelText::ToText(std::array{ static_cast<float>(1 - material.alpha) }) + '\n';
    }
    const std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    text += "OBJECT world\nkids " + QByteArray::number(static_cast<qulonglong>(parts.size())) + '\n';
    for(const auto& [name, part] : parts)
    {
        const QByteArray material = QByteArray::number(static_cast<qulonglong>(model.GetMaterialNumber(part.material)));
        const QString image = NModelInput::GetImageName(materials[model.GetMaterialNumber(part.material)], images);
        text += "OBJECT poly\nname " + NModelText::Quote(name) + '\n';
        text += image.isEmpty() ? QByteArray() : "texture " + NModelText::Quote(image) + '\n';
        text += "numvert " + QByteArray::number(static_cast<qulonglong>(part.points.size())) + '\n' + NModelText::ToList(part.points, "\n") + '\n';
        text += "numsurf " + QByteArray::number(static_cast<qulonglong>(part.triangles.size() / CORNERS)) + '\n';
        for(size_t corner = 0; corner < part.triangles.size(); corner++)
        {
            const quint32 point = part.triangles[corner];
            text += corner % CORNERS == 0 ? "SURF 0x30\nmat " + material + "\nrefs 3\n" : QByteArray(); // smooth, and with two sides
            text += QByteArray::number(point) + ' ' + (part.coords.empty() ? QByteArrayLiteral("0 0") : NModelText::ToText(part.coords[point])) + '\n';
        }
        text += "kids 0\n";
    }
    out.Write(text);
}

}
