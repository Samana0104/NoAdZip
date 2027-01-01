#include "NUsdScene.h"

#include "NModelNames.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3; // of a triangle

template <size_t SIZE>
[[nodiscard]] std::vector<float> Flatten(const std::vector<std::array<float, SIZE>>& vectors)
{
    std::vector<float> numbers;
    numbers.reserve(vectors.size() * SIZE);
    for(const std::array<float, SIZE>& vector : vectors)
    {
        numbers.insert(numbers.end(), vector.begin(), vector.end());
    }
    return numbers;
}

[[nodiscard]] std::vector<float> ToVector(const std::array<float, 3>& numbers)
{
    return { numbers.begin(), numbers.end() };
}

}

size_t NUsdScene::GetWidth(const QByteArray& type)
{
    const auto digit = std::ranges::find_if(type, [](char letter)
                                            {
                                                return letter >= '2' && letter <= '4';
                                            });
    return digit == type.end() ? 1 : static_cast<size_t>(*digit - '0');
}

NUsdNode NUsdScene::MakeMaterial(const NModelInput::NMaterial& material, const QByteArray& name, const QStringList& images)
{
    const QByteArray path = "/Root/Materials/" + name;
    const QString image = NModelInput::GetImageName(material, images);
    NUsdNode node{ .name = name, .type = "Material", .displayName = material.name };
    node.attributes.push_back({ .type = "token", .name = "outputs:surface", .target = path + "/Surface.outputs:surface" });
    NUsdNode surface{ .name = "Surface", .type = "Shader" };
    NUsdAttribute color{ .type = "color3f", .name = "inputs:diffuseColor" };
    if(image.isEmpty())
    {
        color.value = ToVector(NModelText::ToFloats(material.color));
    }
    else
    {
        color.target = path + "/Texture.outputs:rgb";
    }
    surface.attributes = {
        { .type = "token", .name = "info:id", .value = QByteArrayLiteral("UsdPreviewSurface"), .isUniform = true },
        std::move(color),
        { .type = "float", .name = "inputs:opacity", .value = std::vector{ static_cast<float>(material.alpha) } },
        { .type = "float", .name = "inputs:roughness", .value = std::vector{ 1.0F } },
        { .type = "token", .name = "outputs:surface" },
    };
    node.children.push_back(std::move(surface));
    if(!image.isEmpty())
    {
        NUsdNode texture{ .name = "Texture", .type = "Shader" };
        texture.attributes = {
            { .type = "token", .name = "info:id", .value = QByteArrayLiteral("UsdUVTexture"), .isUniform = true },
            { .type = "asset", .name = "inputs:file", .value = image.toUtf8() },
            { .type = "token", .name = "inputs:wrapS", .value = QByteArrayLiteral("repeat") },
            { .type = "token", .name = "inputs:wrapT", .value = QByteArrayLiteral("repeat") },
            { .type = "float2", .name = "inputs:st", .target = path + "/Reader.outputs:result" },
            { .type = "float3", .name = "outputs:rgb" },
        };
        node.children.push_back(std::move(texture));
        NUsdNode reader{ .name = "Reader", .type = "Shader" };
        reader.attributes = {
            { .type = "token", .name = "info:id", .value = QByteArrayLiteral("UsdPrimvarReader_float2"), .isUniform = true },
            { .type = "string", .name = "inputs:varname", .value = QByteArrayLiteral("st") },
            { .type = "float2", .name = "outputs:result" },
        };
        node.children.push_back(std::move(reader));
    }
    return node;
}

NUsdNode NUsdScene::MakePart(const NModelInput::NPart& part, const QByteArray& name, const QByteArray& material)
{
    std::array<float, 3> least = part.points.front();
    std::array<float, 3> most = least;
    for(const std::array<float, 3>& point : part.points)
    {
        for(size_t axis = 0; axis < point.size(); axis++)
        {
            least[axis] = std::min(least[axis], point[axis]);
            most[axis] = std::max(most[axis], point[axis]);
        }
    }
    NUsdNode node{ .name = name, .type = "Mesh", .hasMaterial = true };
    node.attributes = {
        { .type = "bool", .name = "doubleSided", .value = true, .isUniform = true },
        { .type = "float3[]", .name = "extent", .value = Flatten(std::vector{ least, most }) },
        { .type = "int[]", .name = "faceVertexCounts", .value = std::vector<quint32>(part.triangles.size() / CORNERS, static_cast<quint32>(CORNERS)) },
        { .type = "int[]", .name = "faceVertexIndices", .value = part.triangles },
        { .type = NUsdAttribute::RELATION.toByteArray(), .name = "material:binding", .target = "/Root/Materials/" + material },
    };
    const auto addList = [&node](const char* type, const char* field, const auto& vectors, const char* interpolation)
    {
        if(!vectors.empty())
        {
            node.attributes.push_back({ .type = type, .name = field, .value = Flatten(vectors), .interpolation = interpolation });
        }
    };
    addList("normal3f[]", "normals", part.normals, "vertex");
    addList("point3f[]", "points", part.points, "");
    addList("color3f[]", "primvars:displayColor", part.colors, "vertex");
    addList("texCoord2f[]", "primvars:st", part.coords, "vertex");
    node.attributes.push_back({ .type = "token", .name = "subdivisionScheme", .value = QByteArrayLiteral("none"), .isUniform = true });
    return node;
}

NUsdNode NUsdScene::Make(const NModelInput& model, const QStringList& images)
{
    NUsdNode scene{ .name = ROOT_NAME.toByteArray(), .type = "Xform" };
    NUsdNode shared{ .name = "Materials", .type = "Scope" };
    NModelNames unique;
    std::vector<QByteArray> names;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        names.push_back(unique.Add(material.name));
        shared.children.push_back(MakeMaterial(material, names.back(), images));
    }
    scene.children.push_back(std::move(shared));
    NModelNames groups;
    static_cast<void>(groups.Add(QStringLiteral("Materials")));
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        NUsdNode group{ .name = groups.Add(mesh.name), .type = "Xform", .displayName = mesh.name };
        NModelNames parts;
        for(const NModelInput::NPart& part : NModelInput::MakeParts(mesh.shape))
        {
            group.children.push_back(MakePart(part, parts.Add(mesh.name), names[model.GetMaterialNumber(part.material)]));
        }
        scene.children.push_back(std::move(group));
    }
    return scene;
}

void NUsdScene::AddValue(QByteArray& text, const NUsdAttribute& attribute)
{
    constexpr QByteArrayView COMMA = ", ";
    const size_t width = GetWidth(attribute.type);
    const auto addItems = [&text, width, COMMA](const auto& numbers, const auto& add)
    {
        for(size_t index = 0; index < numbers.size(); index++)
        {
            text += index > 0 ? COMMA : QByteArrayView();
            text += width > 1 && index % width == 0 ? "(" : "";
            add(numbers[index]);
            text += width > 1 && index % width == width - 1 ? ")" : "";
        }
    };
    text += attribute.IsArray() ? "[" : "";
    if(const bool* isOn = std::get_if<bool>(&attribute.value))
    {
        text += *isOn ? '1' : '0';
    }
    else if(const std::vector<float>* fractions = std::get_if<std::vector<float>>(&attribute.value))
    {
        addItems(*fractions, [&text](float number)
                 {
                     NModelText::AddNumber(text, number);
                 });
    }
    else if(const std::vector<quint32>* numbers = std::get_if<std::vector<quint32>>(&attribute.value))
    {
        addItems(*numbers, [&text](quint32 number)
                 {
                     text += QByteArray::number(number);
                 });
    }
    else if(const QByteArray* letters = std::get_if<QByteArray>(&attribute.value))
    {
        text += attribute.type == "asset" ? '@' + *letters + '@' : '"' + *letters + '"';
    }
    text += attribute.IsArray() ? "]" : "";
}

void NUsdScene::AddText(QByteArray& text, const NUsdAttribute& attribute, const QByteArray& indent)
{
    text += indent + (attribute.isUniform ? "uniform " : "") + attribute.type + ' ' + attribute.name;
    if(!attribute.target.isEmpty())
    {
        text += (attribute.IsRelation() ? " = <" : ".connect = <") + attribute.target + '>';
    }
    else if(!std::holds_alternative<std::monostate>(attribute.value))
    {
        text += " = ";
        AddValue(text, attribute);
    }
    if(!attribute.interpolation.isEmpty())
    {
        text += " (\n" + indent + "    interpolation = \"" + attribute.interpolation + "\"\n" + indent + ')';
    }
    text += '\n';
}

void NUsdScene::AddText(QByteArray& text, const NUsdNode& node, int depth)
{
    constexpr qsizetype INDENT_SIZE = 4;
    const QByteArray indent(depth * INDENT_SIZE, ' ');
    const QByteArray inner(indent.size() + INDENT_SIZE, ' ');
    text += '\n' + indent + "def " + node.type + " \"" + node.name + '"';
    if(!node.displayName.isEmpty() || node.hasMaterial)
    {
        text += " (\n";
        text += node.displayName.isEmpty() ? QByteArray() : inner + "displayName = " + NModelText::Quote(node.displayName) + '\n';
        text += node.hasMaterial ? inner + "prepend apiSchemas = [\"" + MATERIAL_SCHEMA + "\"]\n" : QByteArray();
        text += indent + ')';
    }
    text += '\n' + indent + "{\n";
    for(const NUsdAttribute& attribute : node.attributes)
    {
        AddText(text, attribute, inner);
    }
    for(const NUsdNode& child : node.children)
    {
        AddText(text, child, depth + 1);
    }
    text += indent + "}\n";
}

QByteArray NUsdScene::ToText(const NUsdNode& scene)
{
    QByteArray text = "#usda 1.0\n(\n    defaultPrim = \"" + scene.name + "\"\n    metersPerUnit = 1\n    upAxis = \"" + UP_AXIS + "\"\n)\n";
    AddText(text, scene, 0);
    return text;
}

}
