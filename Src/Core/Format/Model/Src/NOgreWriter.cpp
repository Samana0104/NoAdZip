#include "NOgreWriter.h"

#include <QFileInfo>
#include <QXmlStreamWriter>

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;

struct NItem
{
    QByteArray name;
    QByteArray material;
    NModelInput::NPart part;
};

[[nodiscard]] QByteArray MakeChunk(quint16 kind, const QByteArray& data)
{
    constexpr quint64 HEAD_SIZE = 6;
    NByteBuilder chunk;
    chunk.AddLe(kind);
    chunk.AddLe(NPackField::Fit<quint32>(HEAD_SIZE + static_cast<quint64>(data.size())));
    chunk.AddBytes(data);
    return QByteArray(chunk.GetBytes());
}

[[nodiscard]] QByteArray MakeGeometry(const NModelInput::NPart& part)
{
    constexpr quint16 GEOMETRY = 0x5000;
    constexpr quint16 FIELDS = 0x5100;
    constexpr quint16 FIELD = 0x5110;
    constexpr quint16 BUFFER = 0x5200;
    constexpr quint16 BUFFER_DATA = 0x5210;
    constexpr quint16 POSITION = 1;
    constexpr quint16 NORMAL = 4;
    constexpr quint16 COORD = 7;
    quint16 step = 0;
    QByteArray fields;
    const auto addField = [&step, &fields](quint16 meaning, quint16 width)
    {
        NByteBuilder field;
        field.AddLe(quint16{ 0 });                    // the buffer
        field.AddLe(static_cast<quint16>(width - 1)); // the kind: a number of floats
        field.AddLe(meaning);
        field.AddLe(step);
        field.AddLe(quint16{ 0 });
        fields += MakeChunk(FIELD, QByteArray(field.GetBytes()));
        step = static_cast<quint16>(step + width * sizeof(float));
    };
    addField(POSITION, 3);
    addField(NORMAL, 3);
    if(!part.coords.empty())
    {
        addField(COORD, 2);
    }
    NByteBuilder points;
    for(size_t point = 0; point < part.points.size(); point++)
    {
        points.AddFloats(part.points[point]);
        points.AddFloats(part.normals[point]);
        if(!part.coords.empty())
        {
            points.AddFloats(std::array{ part.coords[point][0], 1 - part.coords[point][1] });
        }
    }
    NByteBuilder buffer;
    buffer.AddLe(quint16{ 0 });
    buffer.AddLe(step);
    buffer.AddBytes(MakeChunk(BUFFER_DATA, QByteArray(points.GetBytes())));
    NByteBuilder geometry;
    geometry.AddLe(static_cast<quint32>(part.points.size()));
    geometry.AddBytes(MakeChunk(FIELDS, fields));
    geometry.AddBytes(MakeChunk(BUFFER, QByteArray(buffer.GetBytes())));
    const QByteArray chunk = MakeChunk(GEOMETRY, QByteArray(geometry.GetBytes()));
    return chunk;
}

[[nodiscard]] QByteArray MakePart(const NItem& item)
{
    constexpr quint16 PART = 0x4000;
    constexpr quint16 OPERATION = 0x4010;
    constexpr quint16 TRIANGLES = 4;
    const bool isLarge = item.part.points.size() > std::numeric_limits<quint16>::max();
    NByteBuilder data;
    data.AddBytes(item.material + '\n');
    data.AddU8(0); // The points are not shared.
    data.AddLe(NPackField::Fit<quint32>(item.part.triangles.size()));
    data.AddU8(isLarge ? 1 : 0);
    for(const quint32 corner : item.part.triangles)
    {
        if(isLarge)
        {
            data.AddLe(corner);
        }
        else
        {
            data.AddLe(static_cast<quint16>(corner));
        }
    }
    data.AddBytes(MakeGeometry(item.part));
    NByteBuilder operation;
    operation.AddLe(TRIANGLES);
    data.AddBytes(MakeChunk(OPERATION, QByteArray(operation.GetBytes())));
    const QByteArray chunk = MakeChunk(PART, QByteArray(data.GetBytes()));
    return chunk;
}

[[nodiscard]] QByteArray MakeBinary(const std::vector<NItem>& items)
{
    constexpr quint16 HEADER = 0x1000;
    constexpr quint16 MESH = 0x3000;
    constexpr quint16 BOUNDS = 0x9000;
    constexpr quint16 NAMES = 0xA000;
    constexpr quint16 NAME = 0xA100;
    QByteArray mesh(1, '\0'); // does not move
    QByteArray names;
    std::array<float, 3> least = items.front().part.points.front();
    std::array<float, 3> most = least;
    float radius = 0;
    for(size_t number = 0; number < items.size(); number++)
    {
        const NItem& item = items[number];
        mesh += MakePart(item);
        NByteBuilder name;
        name.AddLe(NPackField::Fit<quint16>(number));
        name.AddBytes(item.name + '\n');
        names += MakeChunk(NAME, QByteArray(name.GetBytes()));
        for(const std::array<float, 3>& point : item.part.points)
        {
            radius = std::max(radius, std::hypot(point[0], point[1], point[2]));
            for(size_t axis = 0; axis < point.size(); axis++)
            {
                least[axis] = std::min(least[axis], point[axis]);
                most[axis] = std::max(most[axis], point[axis]);
            }
        }
    }
    NByteBuilder bounds;
    bounds.AddFloats(least);
    bounds.AddFloats(most);
    bounds.AddFloats(std::array{ radius });
    mesh += MakeChunk(BOUNDS, QByteArray(bounds.GetBytes())) + MakeChunk(NAMES, names);
    NByteBuilder head;
    head.AddLe(HEADER);
    head.AddBytes(QByteArrayLiteral("[MeshSerializer_v1.8]\n"));
    return QByteArray(head.GetBytes()) + MakeChunk(MESH, mesh);
}

template <size_t SIZE>
void AddVector(QXmlStreamWriter& xml, const char* element, const std::array<const char*, SIZE>& names, const std::array<float, SIZE>& vector)
{
    xml.writeEmptyElement(element);
    for(size_t axis = 0; axis < SIZE; axis++)
    {
        xml.writeAttribute(names[axis], NModelText::ToText(std::span(vector).subspan(axis, 1)));
    }
}

void AddPart(QXmlStreamWriter& xml, const NItem& item)
{
    const NModelInput::NPart& part = item.part;
    xml.writeStartElement("submesh");
    xml.writeAttribute("material", item.material);
    xml.writeAttribute("usesharedvertices", "false");
    xml.writeAttribute("use32bitindexes", part.points.size() > std::numeric_limits<quint16>::max() ? "true" : "false");
    xml.writeAttribute("operationtype", "triangle_list");
    xml.writeStartElement("faces");
    xml.writeAttribute("count", QString::number(part.triangles.size() / CORNERS));
    for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
    {
        xml.writeEmptyElement("face");
        xml.writeAttribute("v1", QString::number(part.triangles[start]));
        xml.writeAttribute("v2", QString::number(part.triangles[start + 1]));
        xml.writeAttribute("v3", QString::number(part.triangles[start + 2]));
    }
    xml.writeEndElement();
    xml.writeStartElement("geometry");
    xml.writeAttribute("vertexcount", QString::number(part.points.size()));
    xml.writeStartElement("vertexbuffer");
    xml.writeAttribute("positions", "true");
    xml.writeAttribute("normals", "true");
    xml.writeAttribute("texture_coords", part.coords.empty() ? "0" : "1");
    if(!part.coords.empty())
    {
        xml.writeAttribute("texture_coord_dimensions_0", "float2");
    }
    for(size_t point = 0; point < part.points.size(); point++)
    {
        xml.writeStartElement("vertex");
        AddVector<3>(xml, "position", { "x", "y", "z" }, part.points[point]);
        AddVector<3>(xml, "normal", { "x", "y", "z" }, part.normals[point]);
        if(!part.coords.empty())
        {
            AddVector<2>(xml, "texcoord", { "u", "v" }, { part.coords[point][0], 1 - part.coords[point][1] });
        }
        xml.writeEndElement();
    }
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndElement();
}

[[nodiscard]] QByteArray MakeXml(const std::vector<NItem>& items)
{
    QByteArray text;
    QXmlStreamWriter xml(&text);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(1);
    xml.writeStartDocument();
    xml.writeStartElement("mesh");
    xml.writeStartElement("submeshes");
    for(const NItem& item : items)
    {
        AddPart(xml, item);
    }
    xml.writeEndElement();
    xml.writeStartElement("submeshnames");
    for(size_t number = 0; number < items.size(); number++)
    {
        xml.writeEmptyElement("submeshname");
        xml.writeAttribute("name", items[number].name);
        xml.writeAttribute("index", QString::number(number));
    }
    xml.writeEndDocument();
    return text;
}

[[nodiscard]] QByteArray MakeMaterial(const NModelInput::NMaterial& material, const QByteArray& name, const QString& image)
{
    const QByteArray color = NModelText::ToText(NModelText::ToFloats(material.color));
    QByteArray text = "material " + name + "\n{\n\ttechnique\n\t{\n\t\tpass\n\t\t{\n\t\t\tambient " + color + "\n\t\t\tdiffuse " + color + ' ' + NModelText::ToText(std::array{ static_cast<float>(material.alpha) }) + '\n';
    text += material.alpha < 1 ? "\t\t\tscene_blend alpha_blend\n\t\t\tdepth_write off\n" : "";
    text += "\t\t\tcull_hardware none\n\t\t\tcull_software none\n";
    text += image.isEmpty() ? QByteArray() : "\t\t\ttexture_unit\n\t\t\t{\n\t\t\t\ttexture " + (image.contains(QLatin1Char(' ')) ? NModelText::Quote(image) : image.toUtf8()) + "\n\t\t\t}\n";
    text += "\t\t}\n\t}\n}\n\n";
    return text;
}

}

QStringList NOgreWriter::GetSuffixes() const
{
    return { QStringLiteral("mesh"), QStringLiteral("mesh.xml") };
}

void NOgreWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    NModelNames unique;
    std::vector<QByteArray> materials;
    QByteArray looks;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        materials.push_back(unique.Add(material.name));
        looks += MakeMaterial(material, materials.back(), NModelInput::GetImageName(material, images));
    }
    out.AddNeighbor(QStringLiteral("material")).Write(looks);
    std::vector<NItem> items;
    NModelNames names(false);
    for(auto& [name, part] : model.MakeAllParts())
    {
        part.MakeNormals();
        items.push_back({ names.Add(name), materials[model.GetMaterialNumber(part.material)], std::move(part) });
    }
    const QByteArray data = job.suffix == QLatin1StringView("mesh") ? MakeBinary(items) : MakeXml(items);
    out.Write(data);
}

}
