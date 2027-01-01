#include "NFbxWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 VERSION = 7400;

// A node of the tree: values of several kinds, and more nodes
class NNode final
{
public:
    explicit NNode(const char* name)
        : name(name)
    {
    }

    NNode& AddInteger(quint32 number)
    {
        Start('I').AddLe(number);
        return *this;
    }

    NNode& AddNumber(quint64 number)
    {
        Start('L').AddLe(number);
        return *this;
    }

    NNode& AddDouble(double number)
    {
        Start('D').AddLe(std::bit_cast<quint64>(number));
        return *this;
    }

    NNode& AddText(const QByteArray& text)
    {
        AddBlock('S', text);
        return *this;
    }

    NNode& AddBytes(const QByteArray& data)
    {
        AddBlock('R', data);
        return *this;
    }

    NNode& AddList(const std::vector<quint32>& numbers)
    {
        NByteBuilder& list = StartList('i', numbers.size(), sizeof(quint32));
        for(const quint32 number : numbers)
        {
            list.AddLe(number);
        }
        return *this;
    }

    NNode& AddList(const std::vector<double>& numbers)
    {
        NByteBuilder& list = StartList('d', numbers.size(), sizeof(double));
        for(const double number : numbers)
        {
            list.AddLe(std::bit_cast<quint64>(number));
        }
        return *this;
    }

    // The new node stays where it is when more are added.
    NNode& AddChild(const char* childName)
    {
        this->children.emplace_back(childName);
        return this->children.back();
    }

    // start: where the node is in the file
    void Write(NByteBuilder& out, quint64 start) const
    {
        constexpr quint64 HEAD_SIZE = 13;
        NByteBuilder inner;
        quint64 pos = start + HEAD_SIZE + static_cast<quint64>(this->name.size()) + this->values.GetBytes().size();
        for(const NNode& child : this->children)
        {
            const size_t before = inner.GetBytes().size();
            child.Write(inner, pos);
            pos += inner.GetBytes().size() - before;
        }
        if(!this->children.empty())
        {
            inner.AddBytes(QByteArray(static_cast<qsizetype>(HEAD_SIZE), '\0')); // the end of the list
            pos += HEAD_SIZE;
        }
        out.AddLe(NPackField::Fit<quint32>(pos));
        out.AddLe(this->count);
        out.AddLe(NPackField::Fit<quint32>(this->values.GetBytes().size()));
        out.AddU8(static_cast<quint8>(this->name.size()));
        out.AddBytes(this->name);
        out.AddBytes(this->values.GetBytes());
        out.AddBytes(inner.GetBytes());
    }

private:
    NByteBuilder& Start(char kind)
    {
        this->count++;
        this->values.AddU8(static_cast<quint8>(kind));
        return this->values;
    }

    void AddBlock(char kind, const QByteArray& data)
    {
        Start(kind).AddLe(NPackField::Fit<quint32>(static_cast<quint64>(data.size())));
        this->values.AddBytes(data);
    }

    NByteBuilder& StartList(char kind, size_t size, size_t itemSize)
    {
        Start(kind).AddLe(NPackField::Fit<quint32>(size));
        this->values.AddLe(quint32{ 0 }); // not packed
        this->values.AddLe(NPackField::Fit<quint32>(quint64{ size } * itemSize));
        return this->values;
    }

    QByteArray name;
    NByteBuilder values;
    quint32 count = 0;
    std::list<NNode> children;
};

// The name and the kind of an object
[[nodiscard]] QByteArray MakeName(const QString& name, const char* kind)
{
    return name.toUtf8() + QByteArrayLiteral("\0\x01") + kind;
}

// "P": name, kind, and the values
NNode& AddProperty(NNode& list, const char* name, const char* kind, const char* subKind, const char* flags)
{
    NNode& property = list.AddChild("P");
    property.AddText(name).AddText(kind).AddText(subKind).AddText(flags);
    return property;
}

void AddColor(NNode& list, const char* name, const std::array<double, 3>& color)
{
    AddProperty(list, name, "Color", "", "A").AddDouble(color[0]).AddDouble(color[1]).AddDouble(color[2]);
}

template <size_t SIZE>
[[nodiscard]] std::vector<double> Flatten(const std::vector<std::array<float, SIZE>>& vectors)
{
    std::vector<double> numbers;
    numbers.reserve(vectors.size() * SIZE);
    for(const std::array<float, SIZE>& vector : vectors)
    {
        numbers.insert(numbers.end(), vector.begin(), vector.end());
    }
    return numbers;
}

class NSceneBuilder final
{
public:
    explicit NSceneBuilder(const NModelInput& model)
        : model(model)
    {
        const std::vector<NModelInput::NImage>& images = model.GetImages();
        for(size_t image = 0; image < images.size(); image++)
        {
            AddImage(images[image], image);
        }
        const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
        for(size_t material = 0; material < materials.size(); material++)
        {
            AddMaterial(materials[material], material);
        }
        const std::vector<NModelInput::NMesh>& meshes = model.GetMeshes();
        for(size_t mesh = 0; mesh < meshes.size(); mesh++)
        {
            AddMesh(meshes[mesh], mesh);
        }
        if(this->shapeCount == 0)
        {
            ThrowUnsupported(meshes.front().name); // only lines
        }
    }

    [[nodiscard]] std::vector<NNode> Finish()
    {
        NNode definitions("Definitions");
        definitions.AddChild("Version").AddInteger(100);
        const std::array<std::pair<const char*, size_t>, 6> counts{ std::pair("GlobalSettings", size_t{ 1 }), std::pair("Geometry", this->shapeCount), std::pair("Model", this->shapeCount), std::pair("Material", this->model.GetAllMaterials().size()), std::pair("Texture", this->model.GetImages().size()), std::pair("Video", this->model.GetImages().size()) };
        const size_t total = std::accumulate(counts.begin(), counts.end(), size_t{ 0 }, [](size_t sum, const std::pair<const char*, size_t>& count)
                                             {
                                                 return sum + count.second;
                                             });
        definitions.AddChild("Count").AddInteger(NPackField::Fit<quint32>(total));
        for(const auto& [kind, count] : counts)
        {
            if(count > 0)
            {
                NNode& type = definitions.AddChild("ObjectType").AddText(kind);
                type.AddChild("Count").AddInteger(static_cast<quint32>(count));
            }
        }
        return { std::move(definitions), std::move(this->objects), std::move(this->connections) };
    }

private:
    // Each object has a number of its own. 0 is the scene.
    static constexpr quint64 IMAGE_IDS = 1'000'000'000;
    static constexpr quint64 TEXTURE_IDS = 2'000'000'000;
    static constexpr quint64 MATERIAL_IDS = 3'000'000'000;
    static constexpr quint64 SHAPE_IDS = 4'000'000'000;
    static constexpr quint64 MODEL_IDS = 5'000'000'000;

    void Connect(quint64 child, quint64 parent, const char* property = nullptr)
    {
        NNode& connection = this->connections.AddChild("C");
        connection.AddText(property == nullptr ? "OO" : "OP").AddNumber(child).AddNumber(parent);
        if(property != nullptr)
        {
            connection.AddText(property);
        }
    }

    void AddImage(const NModelInput::NImage& image, size_t number)
    {
        const QByteArray path = image.name.toUtf8();
        NNode& video = this->objects.AddChild("Video");
        video.AddNumber(IMAGE_IDS + number).AddText(MakeName(image.name, "Video")).AddText("Clip");
        video.AddChild("Type").AddText("Clip");
        AddProperty(video.AddChild("Properties70"), "Path", "KString", "XRefUrl", "").AddText(path);
        video.AddChild("UseMipMap").AddInteger(0);
        video.AddChild("Filename").AddText(path);
        video.AddChild("RelativeFilename").AddText(path);
        video.AddChild("Content").AddBytes(image.data);

        NNode& texture = this->objects.AddChild("Texture");
        texture.AddNumber(TEXTURE_IDS + number).AddText(MakeName(image.name, "Texture")).AddText("");
        texture.AddChild("Type").AddText("TextureVideoClip");
        texture.AddChild("Version").AddInteger(202);
        texture.AddChild("TextureName").AddText(MakeName(image.name, "Texture"));
        AddProperty(texture.AddChild("Properties70"), "UseMaterial", "bool", "", "").AddInteger(1);
        texture.AddChild("Media").AddText(MakeName(image.name, "Video"));
        texture.AddChild("FileName").AddText(path);
        texture.AddChild("RelativeFilename").AddText(path);
        Connect(IMAGE_IDS + number, TEXTURE_IDS + number);
    }

    void AddMaterial(const NModelInput::NMaterial& material, size_t number)
    {
        NNode& node = this->objects.AddChild("Material");
        node.AddNumber(MATERIAL_IDS + number).AddText(MakeName(material.name, "Material")).AddText("");
        node.AddChild("Version").AddInteger(102);
        node.AddChild("ShadingModel").AddText("lambert");
        node.AddChild("MultiLayer").AddInteger(0);
        NNode& properties = node.AddChild("Properties70");
        AddColor(properties, "DiffuseColor", material.color);
        AddColor(properties, "Diffuse", material.color);
        const double clear = 1 - material.alpha;
        AddColor(properties, "TransparentColor", { clear, clear, clear });
        AddProperty(properties, "TransparencyFactor", "Number", "", "A").AddDouble(clear > 0 ? 1 : 0);
        AddProperty(properties, "Opacity", "double", "Number", "").AddDouble(material.alpha);
        if(material.image != NModelInput::NONE)
        {
            Connect(TEXTURE_IDS + static_cast<quint64>(material.image), MATERIAL_IDS + number, "DiffuseColor");
        }
    }

    // The faces of a mesh. Lines are left out.
    struct NFaces
    {
        std::vector<quint32> points; // the last one of each face has all bits inverted
        std::vector<quint32> coords;
        std::vector<double> normals;
        std::vector<quint32> materials;
        std::vector<size_t> used; // materials of the model that the numbers stand for
        bool hasNormals = true;
    };

    [[nodiscard]] NFaces MakeFaces(const NModelMesh& shape) const
    {
        constexpr quint32 NONE = 0xFFFFFFFF;
        constexpr size_t LEAST_CORNERS = 3;
        NFaces faces;
        size_t start = 0;
        for(const NModelMesh::NFace& face : shape.faces)
        {
            const size_t first = std::exchange(start, face.end);
            if(face.end - first < LEAST_CORNERS)
            {
                continue;
            }
            for(size_t index = first; index < face.end; index++)
            {
                const NModelMesh::NCorner& corner = shape.corners[index];
                faces.points.push_back(index + 1 == face.end ? ~corner.point : corner.point);
                faces.coords.push_back(corner.coord < shape.coords.size() ? corner.coord : NONE);
                faces.hasNormals = faces.hasNormals && corner.normal < shape.normals.size();
                if(faces.hasNormals)
                {
                    const std::array<float, 3>& normal = shape.normals[corner.normal];
                    faces.normals.insert(faces.normals.end(), normal.begin(), normal.end());
                }
            }
            const size_t material = this->model.GetMaterialNumber(face.material);
            const auto known = std::ranges::find(faces.used, material);
            faces.materials.push_back(static_cast<quint32>(known - faces.used.begin()));
            if(known == faces.used.end())
            {
                faces.used.push_back(material);
            }
        }
        return faces;
    }

    static NNode& AddLayer(NNode& geometry, NNode& layer, const char* name, const char* mapping, const char* reference)
    {
        constexpr quint32 LAYER_VERSION = 101;
        NNode& entry = layer.AddChild("LayerElement");
        entry.AddChild("Type").AddText(name);
        entry.AddChild("TypedIndex").AddInteger(0);
        NNode& element = geometry.AddChild(name).AddInteger(0);
        element.AddChild("Version").AddInteger(LAYER_VERSION);
        element.AddChild("Name").AddText("");
        element.AddChild("MappingInformationType").AddText(mapping);
        element.AddChild("ReferenceInformationType").AddText(reference);
        return element;
    }

    void AddMesh(const NModelInput::NMesh& mesh, size_t number)
    {
        const NModelMesh& shape = mesh.shape;
        const NFaces faces = MakeFaces(shape);
        if(faces.points.empty())
        {
            return;
        }
        this->shapeCount++;
        NNode& geometry = this->objects.AddChild("Geometry");
        geometry.AddNumber(SHAPE_IDS + number).AddText(MakeName(mesh.name, "Geometry")).AddText("Mesh");
        geometry.AddChild("GeometryVersion").AddInteger(124);
        geometry.AddChild("Vertices").AddList(Flatten(shape.points));
        geometry.AddChild("PolygonVertexIndex").AddList(faces.points);
        NNode layer("Layer");
        layer.AddInteger(0);
        layer.AddChild("Version").AddInteger(100);
        if(faces.hasNormals)
        {
            AddLayer(geometry, layer, "LayerElementNormal", "ByPolygonVertex", "Direct").AddChild("Normals").AddList(faces.normals);
        }
        if(!shape.colors.empty())
        {
            std::vector<double> colors;
            for(const std::array<float, 3>& color : shape.colors)
            {
                colors.insert(colors.end(), color.begin(), color.end());
                colors.push_back(1);
            }
            std::vector<quint32> places;
            std::ranges::transform(faces.points, std::back_inserter(places), [&shape](quint32 point)
                                   {
                                       return point < shape.points.size() ? point : ~point;
                                   });
            NNode& element = AddLayer(geometry, layer, "LayerElementColor", "ByPolygonVertex", "IndexToDirect");
            element.AddChild("Colors").AddList(colors);
            element.AddChild("ColorIndex").AddList(places);
        }
        if(!shape.coords.empty())
        {
            NNode& element = AddLayer(geometry, layer, "LayerElementUV", "ByPolygonVertex", "IndexToDirect");
            element.AddChild("UV").AddList(Flatten(shape.coords));
            element.AddChild("UVIndex").AddList(faces.coords);
        }
        AddLayer(geometry, layer, "LayerElementMaterial", "ByPolygon", "IndexToDirect").AddChild("Materials").AddList(faces.materials);
        geometry.AddChild("Layer") = std::move(layer);

        NNode& node = this->objects.AddChild("Model");
        node.AddNumber(MODEL_IDS + number).AddText(MakeName(mesh.name, "Model")).AddText("Mesh");
        node.AddChild("Version").AddInteger(232);
        AddProperty(node.AddChild("Properties70"), "DefaultAttributeIndex", "int", "Integer", "").AddInteger(0);
        node.AddChild("Culling").AddText("CullingOff");
        Connect(MODEL_IDS + number, 0);
        Connect(SHAPE_IDS + number, MODEL_IDS + number);
        for(const size_t material : faces.used)
        {
            Connect(MATERIAL_IDS + material, MODEL_IDS + number);
        }
    }

    const NModelInput& model;
    NNode objects{ "Objects" };
    NNode connections{ "Connections" };
    size_t shapeCount = 0;
};

// The number of the file, its time, and the code at its end belong together. Programs check them, so they are always the same.
const QByteArray FILE_ID = QByteArrayLiteral("\x28\xB3\x2A\xEB\xB6\x24\xCC\xC2\xBF\xC8\xB0\x2A\xA9\x2B\xFC\xF1");
const QByteArray FILE_TIME = QByteArrayLiteral("1970-01-01 10:00:00:000");
const QByteArray END_ID = QByteArrayLiteral("\xFA\xBC\xAB\x09\xD0\xC8\xD4\x66\xB1\x76\xFB\x83\x1C\xF7\x26\x7E");
const QByteArray END_MAGIC = QByteArrayLiteral("\xF8\x5A\x8C\x6A\xDE\xF5\xD9\x7E\xEC\xE9\x0C\xE3\x75\x8F\x29\x0B");

[[nodiscard]] std::vector<NNode> MakeStart()
{
    constexpr double CENTIMETERS = 100; // in a unit, which is a meter as in the other formats
    const QByteArray creator = QByteArrayLiteral("NoAdZip");
    NNode header("FBXHeaderExtension");
    header.AddChild("FBXHeaderVersion").AddInteger(1003);
    header.AddChild("FBXVersion").AddInteger(VERSION);
    header.AddChild("EncryptionType").AddInteger(0);
    header.AddChild("Creator").AddText(creator);
    NNode settings("GlobalSettings");
    settings.AddChild("Version").AddInteger(1000);
    NNode& properties = settings.AddChild("Properties70");
    // Up is Y, and front is Z.
    for(const auto& [name, value] : { std::pair("UpAxis", 1U), std::pair("UpAxisSign", 1U), std::pair("FrontAxis", 2U), std::pair("FrontAxisSign", 1U), std::pair("CoordAxis", 0U), std::pair("CoordAxisSign", 1U), std::pair("OriginalUpAxis", 1U), std::pair("OriginalUpAxisSign", 1U) })
    {
        AddProperty(properties, name, "int", "Integer", "").AddInteger(value);
    }
    AddProperty(properties, "UnitScaleFactor", "double", "Number", "").AddDouble(CENTIMETERS);
    AddProperty(properties, "OriginalUnitScaleFactor", "double", "Number", "").AddDouble(CENTIMETERS);
    NNode documents("Documents");
    documents.AddChild("Count").AddInteger(1);
    NNode& document = documents.AddChild("Document");
    document.AddNumber(1).AddText("Scene").AddText("Scene");
    document.AddChild("RootNode").AddNumber(0);
    std::vector<NNode> nodes{ std::move(header), NNode("FileId").AddBytes(FILE_ID), NNode("CreationTime").AddText(FILE_TIME), NNode("Creator").AddText(creator), std::move(settings), std::move(documents), NNode("References") };
    return nodes;
}

}

QStringList NFbxWriter::GetSuffixes() const
{
    return { QStringLiteral("fbx") };
}

void NFbxWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t ALIGNMENT = 16;
    constexpr qsizetype END_SIZE = 120;
    constexpr qsizetype HEAD_SIZE = 13;
    const NModelInput model(job, input);
    NByteBuilder data;
    data.AddBytes(QByteArrayLiteral("Kaydara FBX Binary  \0\x1A\0"));
    data.AddLe(VERSION);
    std::vector<NNode> nodes = MakeStart();
    std::ranges::move(NSceneBuilder(model).Finish(), std::back_inserter(nodes));
    for(const NNode& node : nodes)
    {
        node.Write(data, data.GetBytes().size());
    }
    data.AddBytes(QByteArray(HEAD_SIZE, '\0'));
    data.AddBytes(END_ID);
    data.AddLe(quint32{ 0 });
    // At least one byte
    data.AddU8(0);
    data.Pad(ALIGNMENT);
    data.AddLe(VERSION);
    data.AddBytes(QByteArray(END_SIZE, '\0'));
    data.AddBytes(END_MAGIC);
    out.Write(data.GetBytes());
}

}
