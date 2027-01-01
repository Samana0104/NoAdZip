#include "NAmfWriter.h"

#include <QXmlStreamWriter>

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;

void AddNumbers(QXmlStreamWriter& xml, const char* element, const std::array<const char*, CORNERS>& names, const std::array<float, CORNERS>& numbers)
{
    xml.writeStartElement(element);
    for(size_t index = 0; index < CORNERS; index++)
    {
        xml.writeTextElement(names[index], NModelText::ToText(std::span(numbers).subspan(index, 1)));
    }
}

void AddName(QXmlStreamWriter& xml, const QString& name)
{
    xml.writeStartElement("metadata");
    xml.writeAttribute("type", "name");
    xml.writeCharacters(name);
    xml.writeEndElement();
}

void AddObject(QXmlStreamWriter& xml, const NModelInput& model, const NModelInput::NMesh& mesh)
{
    const NModelMesh& shape = mesh.shape;
    std::map<int, std::vector<std::array<NModelMesh::NCorner, CORNERS>>> volumes; // by the material
    NModelInput::ForEachTriangle(shape, [&volumes](const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
                                 {
                                     volumes[material].push_back(corners);
                                 });
    AddName(xml, mesh.name);
    xml.writeStartElement("mesh");
    xml.writeStartElement("vertices");
    for(size_t point = 0; point < shape.points.size(); point++)
    {
        xml.writeStartElement("vertex");
        AddNumbers(xml, "coordinates", { "x", "y", "z" }, shape.points[point]);
        xml.writeEndElement();
        if(!shape.colors.empty())
        {
            AddNumbers(xml, "color", { "r", "g", "b" }, shape.colors[point]);
            xml.writeEndElement();
        }
        xml.writeEndElement();
    }
    xml.writeEndElement();
    for(const auto& [material, triangles] : volumes)
    {
        xml.writeStartElement("volume");
        xml.writeAttribute("materialid", QString::number(model.GetMaterialNumber(material) + 1));
        for(const std::array<NModelMesh::NCorner, CORNERS>& corners : triangles)
        {
            xml.writeStartElement("triangle");
            xml.writeTextElement("v1", QString::number(corners[0].point));
            xml.writeTextElement("v2", QString::number(corners[1].point));
            xml.writeTextElement("v3", QString::number(corners[2].point));
            xml.writeEndElement();
        }
        xml.writeEndElement();
    }
    xml.writeEndElement();
}

}

QStringList NAmfWriter::GetSuffixes() const
{
    return { QStringLiteral("amf") };
}

void NAmfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    QByteArray text;
    QXmlStreamWriter xml(&text);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(1);
    xml.writeStartDocument();
    xml.writeStartElement("amf");
    xml.writeAttribute("unit", "millimeter");
    xml.writeAttribute("version", "1.1");
    int number = 0;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        number++; // 0 means an empty space
        xml.writeStartElement("material");
        xml.writeAttribute("id", QString::number(number));
        AddName(xml, material.name);
        AddNumbers(xml, "color", { "r", "g", "b" }, NModelText::ToFloats(material.color));
        xml.writeTextElement("a", QString::number(material.alpha));
        xml.writeEndElement();
        xml.writeEndElement();
    }
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        number++;
        xml.writeStartElement("object");
        xml.writeAttribute("id", QString::number(number));
        AddObject(xml, model, mesh);
        xml.writeEndElement();
    }
    xml.writeEndDocument();
    out.Write(text);
}

}
