#include "NIrrlichtWriter.h"

#include <QXmlStreamWriter>

#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

// Alpha, red, green, and blue
[[nodiscard]] QString MakeColor(const std::array<double, 3>& color, double alpha)
{
    constexpr double MAX_PART = 255;
    QString text;
    for(const double part : { alpha, color[0], color[1], color[2] })
    {
        text += QStringLiteral("%1").arg(std::lround(std::clamp(part, 0.0, 1.0) * MAX_PART), 2, 16, QLatin1Char('0'));
    }
    return text;
}

void AddSetting(QXmlStreamWriter& xml, const char* kind, const char* name, const QString& value)
{
    xml.writeEmptyElement(kind);
    xml.writeAttribute("name", name);
    xml.writeAttribute("value", value);
}

}

QStringList NIrrlichtWriter::GetSuffixes() const
{
    return { QStringLiteral("irrmesh") };
}

void NIrrlichtWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    QByteArray text;
    QXmlStreamWriter xml(&text);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(1);
    xml.writeStartDocument();
    xml.writeStartElement("mesh");
    xml.writeDefaultNamespace("http://irrlicht.sourceforge.net/IRRMESH_09_2007");
    xml.writeAttribute("version", "1.0");
    // The program has 16 bits for the number of a point.
    for(auto& [name, part] : model.MakeAllParts({ .points = std::numeric_limits<quint16>::max() }))
    {
        part.MakeNormals();
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const QString color = MakeColor(material.color, material.alpha);
        xml.writeStartElement("buffer");
        xml.writeStartElement("material");
        AddSetting(xml, "enum", "Type", material.alpha < 1 ? QStringLiteral("trans_vertex_alpha") : QStringLiteral("solid"));
        AddSetting(xml, "color", "Ambient", color);
        AddSetting(xml, "color", "Diffuse", color);
        AddSetting(xml, "color", "Emissive", QStringLiteral("00000000"));
        AddSetting(xml, "color", "Specular", QStringLiteral("00000000"));
        AddSetting(xml, "texture", "Texture1", NModelInput::GetImageName(material, images));
        AddSetting(xml, "bool", "BackfaceCulling", QStringLiteral("false"));
        xml.writeEndElement();
        xml.writeStartElement("vertices");
        xml.writeAttribute("type", "standard");
        xml.writeAttribute("vertexCount", QString::number(part.points.size()));
        const std::vector<std::array<float, 2>> coords = NModelText::TurnCoords(part.coords);
        QByteArray numbers = "\n";
        for(size_t point = 0; point < part.points.size(); point++)
        {
            const QString own = part.colors.empty() ? color : MakeColor({ part.colors[point][0], part.colors[point][1], part.colors[point][2] }, material.alpha);
            numbers += NModelText::ToText(part.points[point]) + ' ' + NModelText::ToText(part.normals[point]) + ' ' + own.toLatin1() + ' ' + (coords.empty() ? QByteArrayLiteral("0.0 0.0") : NModelText::ToText(coords[point])) + '\n';
        }
        xml.writeCharacters(numbers);
        xml.writeEndElement();
        xml.writeStartElement("indices");
        xml.writeAttribute("indexCount", QString::number(part.triangles.size()));
        numbers = "\n";
        for(size_t corner = 0; corner < part.triangles.size(); corner++)
        {
            numbers += QByteArray::number(part.triangles[corner]) + (corner % CORNERS == CORNERS - 1 ? '\n' : ' ');
        }
        xml.writeCharacters(numbers);
        xml.writeEndElement();
        xml.writeEndElement();
    }
    xml.writeEndDocument();
    out.Write(text);
}

}
