#include "NOpenGexWriter.h"

#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

template <size_t SIZE>
[[nodiscard]] QByteArray MakeList(const char* meaning, const std::vector<std::array<float, SIZE>>& vectors)
{
    QByteArray text;
    if(!vectors.empty())
    {
        text = QByteArray("\t\tVertexArray (attrib = \"") + meaning + "\")\n\t\t{\n\t\t\tfloat[" + QByteArray::number(static_cast<qulonglong>(SIZE)) + "]\n\t\t\t{\n\t\t\t\t" + NModelText::ToList(vectors, ", ", "{", "}", ", ") + "\n\t\t\t}\n\t\t}\n\n";
    }
    return text;
}

[[nodiscard]] QByteArray MakeShape(const NModelInput::NPart& part)
{
    constexpr size_t CORNERS = 3;
    QByteArray text = "\tMesh (primitive = \"triangles\")\n\t{\n" + MakeList("position", part.points) + MakeList("normal", part.normals) + MakeList("color", part.colors) + MakeList("texcoord", part.coords);
    text += "\t\tIndexArray\n\t\t{\n\t\t\tunsigned_int32[3]\n\t\t\t{\n\t\t\t\t";
    for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
    {
        text += start > 0 ? ", " : "";
        text += '{' + QByteArray::number(part.triangles[start]) + ", " + QByteArray::number(part.triangles[start + 1]) + ", " + QByteArray::number(part.triangles[start + 2]) + '}';
    }
    text += "\n\t\t\t}\n\t\t}\n\t}\n";
    return text;
}

}

QStringList NOpenGexWriter::GetSuffixes() const
{
    return { QStringLiteral("ogex") };
}

void NOpenGexWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    QByteArray text = QByteArrayLiteral("Metric (key = \"distance\") {float {1.0}}\nMetric (key = \"angle\") {float {1.0}}\nMetric (key = \"time\") {float {1.0}}\nMetric (key = \"up\") {string {\"y\"}}\n\n");
    const std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    for(size_t number = 0; number < parts.size(); number++)
    {
        const QByteArray id = QByteArray::number(static_cast<qulonglong>(number));
        const QByteArray material = QByteArray::number(static_cast<qulonglong>(model.GetMaterialNumber(parts[number].second.material)));
        text += "GeometryNode $node" + id + "\n{\n\tName {string {" + NModelText::Quote(parts[number].first) + "}}\n\tObjectRef {ref {$shape" + id + "}}\n\tMaterialRef (index = 0) {ref {$material" + material + "}}\n}\n\n";
    }
    for(size_t number = 0; number < parts.size(); number++)
    {
        text += "GeometryObject $shape" + QByteArray::number(static_cast<qulonglong>(number)) + "\n{\n" + MakeShape(parts[number].second) + "}\n\n";
    }
    size_t number = 0;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        const QString image = NModelInput::GetImageName(material, images);
        text += "Material $material" + QByteArray::number(static_cast<qulonglong>(number)) + "\n{\n\tName {string {" + NModelText::Quote(material.name) + "}}\n\n";
        text += "\tColor (attrib = \"diffuse\") {float[3] {" + NModelText::ToList(std::vector{ NModelText::ToFloats(material.color) }, {}, "{", "}", ", ") + "}}\n";
        text += material.alpha < 1 ? "\tParam (attrib = \"opacity\") {float {" + NModelText::ToText(std::array{ static_cast<float>(material.alpha) }) + "}}\n" : QByteArray();
        text += image.isEmpty() ? QByteArray() : "\tTexture (attrib = \"diffuse\") {string {" + NModelText::Quote(image) + "}}\n";
        text += "}\n\n";
        number++;
    }
    out.Write(text);
}

}
