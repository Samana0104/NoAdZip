#include "NX3dWriter.h"

#include <QXmlStreamWriter>

#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

// A thing in the scene, which is written as XML or in the words of VRML
struct NNode
{
    enum class NValue
    {
        PLAIN, // numbers and switches
        LIST,  // of numbers
        TEXTS  // a list with one text
    };
    struct NField
    {
        QByteArray name;
        QByteArray value;
        NValue kind = NValue::PLAIN;
    };

    QByteArray type;
    QByteArray place; // the field of the parent that holds this
    QByteArray name;
    std::vector<NField> fields;
    std::vector<NNode> children;
};

[[nodiscard]] NNode MakeLook(const NModelInput::NMaterial& material, const QStringList& images)
{
    NNode surface{ "Material", "material", {}, {}, {} };
    surface.fields.push_back({ "diffuseColor", NModelText::ToText(NModelText::ToFloats(material.color)) });
    if(material.alpha < 1)
    {
        surface.fields.push_back({ "transparency", NModelText::ToText(std::array{ static_cast<float>(1 - material.alpha) }) });
    }
    NNode look{ "Appearance", "appearance", {}, {}, {} };
    look.children.push_back(std::move(surface));
    const QString image = NModelInput::GetImageName(material, images);
    if(!image.isEmpty())
    {
        NNode texture{ "ImageTexture", "texture", {}, {}, {} };
        texture.fields.push_back({ "url", NModelText::Quote(image), NNode::NValue::TEXTS });
        look.children.push_back(std::move(texture));
    }
    return look;
}

[[nodiscard]] NNode MakeShape(const NModelInput::NPart& part, const NNode& look)
{
    NNode faces{ "IndexedFaceSet", "geometry", {}, {}, {} };
    faces.fields.push_back({ "solid", "false" });
    QByteArray indices;
    for(size_t corner = 0; corner < part.triangles.size(); corner++)
    {
        constexpr size_t CORNERS = 3;
        indices += QByteArray::number(part.triangles[corner]);
        indices += corner % CORNERS == CORNERS - 1 ? " -1 " : " ";
    }
    faces.fields.push_back({ "coordIndex", indices.trimmed(), NNode::NValue::LIST });
    const auto add = [&faces](const char* type, const char* place, const char* field, const auto& vectors)
    {
        if(!vectors.empty())
        {
            NNode list{ type, place, {}, {}, {} };
            list.fields.push_back({ field, NModelText::ToList(vectors, ", "), NNode::NValue::LIST });
            faces.children.push_back(std::move(list));
        }
    };
    add("Coordinate", "coord", "point", part.points);
    add("Normal", "normal", "vector", part.normals);
    add("TextureCoordinate", "texCoord", "point", part.coords);
    add("Color", "color", "color", part.colors);
    NNode shape{ "Shape", "children", {}, {}, {} };
    shape.children.push_back(look);
    shape.children.push_back(std::move(faces));
    return shape;
}

void WriteXml(QXmlStreamWriter& xml, const NNode& node)
{
    xml.writeStartElement(node.type);
    if(!node.name.isEmpty())
    {
        xml.writeAttribute("DEF", node.name);
    }
    for(const NNode::NField& field : node.fields)
    {
        xml.writeAttribute(field.name, field.value);
    }
    for(const NNode& child : node.children)
    {
        WriteXml(xml, child);
    }
    xml.writeEndElement();
}

void WriteWords(QByteArray& text, const NNode& node, qsizetype depth)
{
    const QByteArray indent((depth + 1) * 2, ' ');
    text += node.name.isEmpty() ? QByteArray() : "DEF " + node.name + ' ';
    text += node.type + " {\n";
    for(const NNode::NField& field : node.fields)
    {
        const bool isList = field.kind != NNode::NValue::PLAIN;
        text += indent + field.name + (isList ? " [ " : " ") + (field.value == "false" ? QByteArray("FALSE") : field.value) + (isList ? " ]\n" : "\n");
    }
    // A shape has one of each, and a group has a list.
    const bool isGroup = !node.children.empty() && node.children.front().place == "children";
    text += isGroup ? indent + "children [\n" : QByteArray();
    for(const NNode& child : node.children)
    {
        text += indent + (isGroup ? QByteArray("  ") : child.place + ' ');
        WriteWords(text, child, depth + (isGroup ? 2 : 1));
    }
    text += isGroup ? indent + "]\n" : QByteArray();
    text += QByteArray(depth * 2, ' ') + "}\n";
}

}

QStringList NX3dWriter::GetSuffixes() const
{
    return { QStringLiteral("x3d"), QStringLiteral("x3dv"), QStringLiteral("wrl") };
}

void NX3dWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    std::vector<NNode> looks;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        looks.push_back(MakeLook(material, images));
    }
    NModelNames names(false);
    std::vector<NNode> scene;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        NNode group{ "Group", "children", names.Add(mesh.name), {}, {} };
        for(const NModelInput::NPart& part : NModelInput::MakeParts(mesh.shape))
        {
            group.children.push_back(MakeShape(part, looks[model.GetMaterialNumber(part.material)]));
        }
        scene.push_back(std::move(group));
    }

    QByteArray text;
    if(job.suffix == QLatin1StringView("x3d"))
    {
        QXmlStreamWriter xml(&text);
        xml.setAutoFormatting(true);
        xml.setAutoFormattingIndent(1);
        xml.writeStartDocument();
        xml.writeDTD("<!DOCTYPE X3D PUBLIC \"ISO//Web3D//DTD X3D 3.3//EN\" \"http://www.web3d.org/specifications/x3d-3.3.dtd\">");
        xml.writeStartElement("X3D");
        xml.writeAttribute("profile", "Interchange");
        xml.writeAttribute("version", "3.3");
        xml.writeStartElement("Scene");
        for(const NNode& node : scene)
        {
            WriteXml(xml, node);
        }
        xml.writeEndDocument();
    }
    else
    {
        text = job.suffix == QLatin1StringView("wrl") ? QByteArrayLiteral("#VRML V2.0 utf8\n") : QByteArrayLiteral("#X3D V3.3 utf8\nPROFILE Interchange\n");
        for(const NNode& node : scene)
        {
            WriteWords(text, node, 0);
        }
    }
    out.Write(text);
}

}
