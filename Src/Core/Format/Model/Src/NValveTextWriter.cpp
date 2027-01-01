#include "NValveTextWriter.h"

#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"

namespace NoAdZip
{

QStringList NValveTextWriter::GetSuffixes() const
{
    return { QStringLiteral("smd") };
}

void NValveTextWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    QByteArray text = QByteArrayLiteral("version 1\nnodes\n0 \"root\" -1\nend\nskeleton\ntime 0\n0 0.0 0.0 0.0 0.0 0.0 0.0\nend\ntriangles\n");
    NModelNames names;
    std::vector<QByteArray> titles; // the picture says more than the name
    for(const NModelInput::NMaterial& material : materials)
    {
        const QString image = NModelInput::GetImageName(material, images);
        titles.push_back(image.isEmpty() ? names.Add(material.name) : image.toUtf8());
    }
    for(auto& [name, part] : model.MakeAllParts())
    {
        part.MakeNormals();
        const QByteArray& title = titles[model.GetMaterialNumber(part.material)];
        for(size_t corner = 0; corner < part.triangles.size(); corner++)
        {
            const quint32 point = part.triangles[corner];
            text += corner % CORNERS == 0 ? title + '\n' : QByteArray();
            text += "0 " + NModelText::ToText(part.points[point]) + ' ' + NModelText::ToText(part.normals[point]) + ' ' + (part.coords.empty() ? QByteArrayLiteral("0.0 0.0") : NModelText::ToText(part.coords[point])) + '\n';
        }
    }
    text += "end\n";
    out.Write(text);
}

}
