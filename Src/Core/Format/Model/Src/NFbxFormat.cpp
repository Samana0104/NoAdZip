#include "NFbxFormat.h"

#include "NDocumentFiles.h"
#include "NFbxTree.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

using NTreePtr = std::shared_ptr<const NFbxTree>;

// Turns "Name", 0, 1, "Class" into "Class::Name", as in text files.
[[nodiscard]] QByteArray GetFullName(const QByteArray& name)
{
    const qsizetype mark = name.indexOf(QByteArrayView("\0\1", 2));
    const QByteArray full = mark < 0 ? name : name.mid(mark + 2) + "::" + name.left(mark);
    return full;
}

// The last part of a path that can come from any system
[[nodiscard]] QString GetFileName(const QByteArray& path)
{
    const QString name = QString::fromUtf8(path).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
    return name;
}

// One layer of values for the corners, such as the normals
struct NLayer
{
    enum class NMapping
    {
        CORNER,
        POINT,
        FACE,
        SAME
    };

    NMapping mapping = NMapping::CORNER;
    bool hasIndices = false;
    std::vector<double> indices;

    [[nodiscard]] quint32 Find(size_t corner, size_t point, size_t face, size_t valueCount) const
    {
        size_t place = 0;
        switch(this->mapping)
        {
        case NMapping::CORNER:
            place = corner;
            break;
        case NMapping::POINT:
            place = point;
            break;
        case NMapping::FACE:
            place = face;
            break;
        case NMapping::SAME:
            break;
        }
        double index = static_cast<double>(place);
        if(this->hasIndices)
        {
            index = place < this->indices.size() ? this->indices[place] : -1;
        }
        return index >= 0 && index < static_cast<double>(valueCount) ? static_cast<quint32>(index) : NModelMesh::NONE;
    }
};

[[nodiscard]] NLayer ReadLayer(const NFbxTree& tree, const NFbxNode& node, QByteArrayView indexName)
{
    const QByteArray mapping = node.GetText("MappingInformationType");
    NLayer layer;
    if(mapping == "ByVertice" || mapping == "ByVertex")
    {
        layer.mapping = NLayer::NMapping::POINT;
    }
    else if(mapping == "ByPolygon")
    {
        layer.mapping = NLayer::NMapping::FACE;
    }
    else if(mapping == "AllSame")
    {
        layer.mapping = NLayer::NMapping::SAME;
    }
    const NFbxNode* const indices = node.Find(indexName);
    if(indices != nullptr && node.GetText("ReferenceInformationType") != "Direct")
    {
        layer.hasIndices = true;
        layer.indices = tree.ReadNumbers(*indices);
    }
    return layer;
}

template <size_t SIZE>
[[nodiscard]] std::vector<std::array<float, SIZE>> Group(const std::vector<double>& numbers)
{
    std::vector<std::array<float, SIZE>> groups(numbers.size() / SIZE);
    for(size_t index = 0; index < groups.size() * SIZE; index++)
    {
        groups[index / SIZE][index % SIZE] = static_cast<float>(numbers[index]);
    }
    return groups;
}

[[nodiscard]] NModelMeshPtr LoadMesh(const NFbxTree& tree, const NFbxNode& geometry)
{
    const NFbxNode* const points = geometry.Find("Vertices");
    const NFbxNode* const polygons = geometry.Find("PolygonVertexIndex");
    auto mesh = std::make_shared<NModelMesh>();
    if(points == nullptr || polygons == nullptr)
    {
        return mesh;
    }
    mesh->points = Group<3>(tree.ReadNumbers(*points));
    NLayer normals;
    NLayer coords;
    NLayer materials;
    const NFbxNode* const normalNode = geometry.Find("LayerElementNormal");
    if(normalNode != nullptr && normalNode->Find("Normals") != nullptr)
    {
        normals = ReadLayer(tree, *normalNode, "NormalsIndex");
        mesh->normals = Group<3>(tree.ReadNumbers(*normalNode->Find("Normals")));
    }
    const NFbxNode* const coordNode = geometry.Find("LayerElementUV");
    if(coordNode != nullptr && coordNode->Find("UV") != nullptr)
    {
        coords = ReadLayer(tree, *coordNode, "UVIndex");
        mesh->coords = Group<2>(tree.ReadNumbers(*coordNode->Find("UV")));
    }
    const NFbxNode* const materialNode = geometry.Find("LayerElementMaterial");
    if(materialNode != nullptr)
    {
        materials = ReadLayer(tree, *materialNode, "Materials");
    }

    const std::vector<double> indices = tree.ReadNumbers(*polygons);
    mesh->corners.reserve(indices.size());
    for(size_t corner = 0; corner < indices.size(); corner++)
    {
        const qint64 stored = std::abs(indices[corner]) <= NModelMesh::NONE ? static_cast<qint64>(indices[corner]) : 0;
        const bool isLast = stored < 0; // the last corner of a face has all bits inverted
        const size_t point = static_cast<size_t>(isLast ? ~stored : stored);
        if(point >= mesh->points.size())
        {
            ThrowDamaged();
        }
        const size_t face = mesh->faces.size();
        mesh->corners.push_back({ static_cast<quint32>(point), coords.Find(corner, point, face, mesh->coords.size()), normals.Find(corner, point, face, mesh->normals.size()) });
        if(isLast)
        {
            const quint32 material = materials.hasIndices ? materials.Find(corner, point, face, std::numeric_limits<int>::max()) : NModelMesh::NONE;
            mesh->EndFace(static_cast<int>(material));
        }
    }
    return mesh;
}

// The properties of an object: "P: name, type, ..., values"
class NProperties final
{
public:
    explicit NProperties(const NFbxNode& object)
    {
        constexpr size_t NEW_START = 4;
        constexpr size_t OLD_START = 3;
        const NFbxNode* const list = object.Find("Properties70");
        const NFbxNode* const oldList = object.Find("Properties60");
        const size_t start = list != nullptr ? NEW_START : OLD_START;
        const NFbxNode* const used = list != nullptr ? list : oldList;
        if(used == nullptr)
        {
            return;
        }
        for(const NFbxNode& property : used->children)
        {
            if(!property.values.empty())
            {
                std::vector<double> numbers;
                for(size_t index = start; index < property.values.size(); index++)
                {
                    numbers.push_back(property.values[index].number);
                }
                this->properties.insert(property.values.front().text, std::move(numbers));
            }
        }
    }

    [[nodiscard]] double GetNumber(const QByteArray& name, double missing) const
    {
        const auto found = this->properties.constFind(name);
        return found == this->properties.cend() || found->empty() ? missing : found->front();
    }

    [[nodiscard]] std::array<double, 3> GetVector(const QByteArray& name, double missing) const
    {
        const auto found = this->properties.constFind(name);
        std::array<double, 3> vector{ missing, missing, missing };
        if(found != this->properties.cend() && found->size() >= vector.size())
        {
            std::copy_n(found->begin(), vector.size(), vector.begin());
        }
        return vector;
    }

    [[nodiscard]] bool Contains(const QByteArray& name) const
    {
        const bool isKnown = this->properties.contains(name);
        return isKnown;
    }

private:
    QHash<QByteArray, std::vector<double>> properties;
};

[[nodiscard]] NModelPlace TurnBy(const std::array<double, 3>& angles, int order)
{
    // Which axis comes first, second, and third
    static constexpr std::array<std::array<int, 3>, 6> ORDERS{ { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 2, 0 }, { 1, 0, 2 }, { 2, 0, 1 }, { 2, 1, 0 } } };
    const std::array<int, 3>& axes = ORDERS[order >= 0 && order < static_cast<int>(ORDERS.size()) ? static_cast<size_t>(order) : 0];
    NModelPlace place;
    for(const int axis : axes)
    {
        place = NModelPlace::TurnAxis(axis, angles[static_cast<size_t>(axis)]) * place;
    }
    return place;
}

[[nodiscard]] NModelPlace MoveBy(const std::array<double, 3>& offset)
{
    const NModelPlace place = NModelPlace::Move(offset[0], offset[1], offset[2]);
    return place;
}

[[nodiscard]] NModelPlace ScaleBy(const std::array<double, 3>& factors)
{
    const NModelPlace place = NModelPlace::Scale(factors[0], factors[1], factors[2]);
    return place;
}

// Where a model is, compared to the one it belongs to
[[nodiscard]] NModelPlace GetPlace(const NProperties& properties)
{
    const std::array<double, 3> turnCenter = properties.GetVector("RotationPivot", 0);
    const std::array<double, 3> scaleCenter = properties.GetVector("ScalingPivot", 0);
    const NModelPlace turnPivot = MoveBy(turnCenter);
    const NModelPlace scalePivot = MoveBy(scaleCenter);
    const std::array<NModelPlace, 11> steps{
        MoveBy(properties.GetVector("Lcl Translation", 0)),
        MoveBy(properties.GetVector("RotationOffset", 0)),
        turnPivot,
        TurnBy(properties.GetVector("PreRotation", 0), 0),
        TurnBy(properties.GetVector("Lcl Rotation", 0), static_cast<int>(properties.GetNumber("RotationOrder", 0))),
        TurnBy(properties.GetVector("PostRotation", 0), 0).Invert(),
        turnPivot.Invert(),
        MoveBy(properties.GetVector("ScalingOffset", 0)),
        scalePivot,
        ScaleBy(properties.GetVector("Lcl Scaling", 1)),
        scalePivot.Invert(),
    };
    NModelPlace place;
    for(const NModelPlace& step : steps)
    {
        place = place * step;
    }
    return place;
}

class NFbxReader final
{
public:
    explicit NFbxReader(const NFileReaderPtr& file)
        : file(file)
        , tree(std::make_shared<const NFbxTree>(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        ReadObjects();
        ReadConnections();
        AddVideos();
        AddMaterials();
        AddMeshes();
        this->files.Finish();
        if(NFbxTree::IsBinary(this->file->Peek(0, NFbxTree::HEAD_SIZE)))
        {
            this->files.AddText(QStringLiteral("scene.txt"), this->tree->MakeText());
        }
        return std::move(this->reader);
    }

private:
    struct NObject
    {
        const NFbxNode* node = nullptr;
        QByteArray name;
        std::vector<QByteArray> parents;
        // The objects that belong to this one, and the property they are for
        std::vector<std::pair<QByteArray, QByteArray>> children;
    };

    void ReadObjects()
    {
        const NFbxNode* const objects = this->tree->GetRoot().Find("Objects");
        if(objects == nullptr)
        {
            return;
        }
        for(const NFbxNode& node : objects->children)
        {
            if(node.values.empty())
            {
                continue;
            }
            // Version 7 has numbers, and older ones only have names.
            const NFbxValue& first = node.values.front();
            const bool hasNumber = first.kind == NFbxValue::NKind::NUMBER;
            NObject object;
            object.node = &node;
            const QByteArray full = GetFullName(hasNumber && node.values.size() > 1 ? node.values[1].text : first.text);
            const qsizetype mark = full.indexOf("::");
            object.name = mark < 0 ? full : full.mid(mark + 2);
            const QByteArray key = hasNumber ? QByteArray::number(first.integer) : full;
            this->order.push_back(key);
            this->objects.insert(key, std::move(object));
        }
    }

    void ReadConnections()
    {
        const NFbxNode* const connections = this->tree->GetRoot().Find("Connections");
        if(connections == nullptr)
        {
            return;
        }
        for(const NFbxNode& node : connections->children)
        {
            if(node.values.size() < 3)
            {
                continue;
            }
            const auto getKey = [&node](size_t index)
            {
                const NFbxValue& value = node.values[index];
                const QByteArray key = value.kind == NFbxValue::NKind::NUMBER ? QByteArray::number(value.integer) : GetFullName(value.text);
                return key;
            };
            const QByteArray child = getKey(1);
            const QByteArray parent = getKey(2);
            const auto childObject = this->objects.find(child);
            if(childObject != this->objects.end())
            {
                childObject->parents.push_back(parent);
            }
            const auto parentObject = this->objects.find(parent);
            if(parentObject != this->objects.end())
            {
                parentObject->children.emplace_back(child, node.values.size() > 3 ? node.values[3].text : QByteArray());
            }
        }
    }

    // The pictures that are stored in the file
    void AddVideos()
    {
        for(const QByteArray& key : this->order)
        {
            const NFbxNode& node = *this->objects[key].node;
            if(node.name != "Video")
            {
                continue;
            }
            QByteArray path = node.GetText("RelativeFilename");
            path = path.isEmpty() ? node.GetText("Filename") : path;
            path = path.isEmpty() ? node.GetText("FileName") : path;
            QString texture = GetFileName(path);
            const NFbxNode* const content = node.Find("Content");
            if(content != nullptr && !content->values.empty())
            {
                const NFbxValue& value = content->values.front();
                if(value.kind == NFbxValue::NKind::BYTES && value.data.size > 0)
                {
                    texture = this->files.AddTexture(texture, this->file, value.data);
                }
                else
                {
                    QByteArray data;
                    for(const NFbxValue& part : content->values)
                    {
                        data += QByteArray::fromBase64(part.text);
                    }
                    if(!data.isEmpty())
                    {
                        texture = this->files.AddTexture(texture, this->file, data);
                    }
                }
            }
            this->videos.insert(key, texture);
        }
    }

    // The picture of a texture object
    [[nodiscard]] QString FindTexture(const QByteArray& key) const
    {
        const auto object = this->objects.constFind(key);
        if(object == this->objects.cend() || object->node->name != "Texture")
        {
            return {};
        }
        for(const auto& [child, property] : object->children)
        {
            const auto video = this->videos.constFind(child);
            if(video != this->videos.cend() && !video->isEmpty())
            {
                return *video;
            }
        }
        const QByteArray path = object->node->GetText("RelativeFilename");
        const QString name = GetFileName(path.isEmpty() ? object->node->GetText("FileName") : path);
        // Without a connection, a picture with the same name is the one.
        for(const QString& video : this->videos)
        {
            if(video.section(QLatin1Char('/'), -1).compare(name, Qt::CaseInsensitive) == 0)
            {
                return video;
            }
        }
        return name;
    }

    void AddMaterials()
    {
        for(const QByteArray& key : this->order)
        {
            const NObject& object = this->objects[key];
            if(object.node->name != "Material")
            {
                continue;
            }
            const NProperties properties(*object.node);
            NModelMaterial material;
            material.name = QString::fromUtf8(object.name);
            const QByteArray oldColor = "Diffuse";
            material.color = properties.GetVector(properties.Contains(oldColor) ? oldColor : QByteArray("DiffuseColor"), 0.8);
            material.alpha = properties.GetNumber("Opacity", 1);
            for(const auto& [child, property] : object.children)
            {
                const QByteArray lower = property.toLower();
                if(material.texture.isEmpty() && (lower.contains("diffuse") || lower.contains("color")))
                {
                    material.texture = FindTexture(child);
                }
            }
            this->materials.insert(key, this->files.AddMaterial(std::move(material)));
        }
    }

    void AddMeshes()
    {
        QSet<QByteArray> used;
        for(const QByteArray& key : this->order)
        {
            const NObject& object = this->objects[key];
            if(object.node->name == "Model")
            {
                if(object.node->Find("Vertices") != nullptr) // in older files
                {
                    AddMesh(*object.node, key);
                }
                for(const auto& [child, property] : object.children)
                {
                    const auto geometry = this->objects.constFind(child);
                    if(geometry != this->objects.cend() && geometry->node->name == "Geometry" && geometry->node->Find("Vertices") != nullptr && geometry->node->Find("PolygonVertexIndex") != nullptr)
                    {
                        AddMesh(*geometry->node, key);
                        used.insert(child);
                    }
                }
            }
        }
        for(const QByteArray& key : this->order)
        {
            const NObject& object = this->objects[key];
            if(object.node->name == "Geometry" && !used.contains(key) && object.node->Find("PolygonVertexIndex") != nullptr)
            {
                this->files.AddMesh(QString::fromUtf8(object.name), MakeLoader(*object.node));
            }
        }
    }

    [[nodiscard]] NModelFiles::NLoadMesh MakeLoader(const NFbxNode& geometry) const
    {
        return [tree = this->tree, node = &geometry]
        {
            NModelMeshPtr mesh = LoadMesh(*tree, *node);
            return mesh;
        };
    }

    void AddMesh(const NFbxNode& geometry, const QByteArray& model)
    {
        const NObject& object = this->objects[model];
        std::vector<int> used;
        for(const auto& [child, property] : object.children)
        {
            const auto material = this->materials.constFind(child);
            if(material != this->materials.cend())
            {
                used.push_back(*material);
            }
            else if(!used.empty())
            {
                const QString texture = FindTexture(child); // older files connect it to the model
                if(!texture.isEmpty())
                {
                    this->files.SetTexture(used.back(), texture);
                }
            }
        }
        const NProperties properties(*object.node);
        const NModelPlace inner = MoveBy(properties.GetVector("GeometricTranslation", 0)) * (TurnBy(properties.GetVector("GeometricRotation", 0), 0) * ScaleBy(properties.GetVector("GeometricScaling", 1)));
        this->files.AddMesh(QString::fromUtf8(object.name), MakeLoader(geometry), GetWorldPlace(model) * inner, std::move(used));
    }

    [[nodiscard]] NModelPlace GetWorldPlace(QByteArray key) const
    {
        constexpr int MAX_LEVELS = 1000;
        NModelPlace place;
        for(int level = 0; level < MAX_LEVELS && !key.isEmpty(); level++)
        {
            const auto object = this->objects.constFind(key);
            if(object == this->objects.cend() || object->node->name != "Model")
            {
                break;
            }
            place = GetPlace(NProperties(*object->node)) * place;
            key.clear();
            for(const QByteArray& parent : object->parents)
            {
                const auto candidate = this->objects.constFind(parent);
                if(candidate != this->objects.cend() && candidate->node->name == "Model")
                {
                    key = parent;
                    break;
                }
            }
        }
        return place;
    }

    NFileReaderPtr file;
    NTreePtr tree;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<QByteArray, NObject> objects;
    std::vector<QByteArray> order;
    QHash<QByteArray, QString> videos;
    QHash<QByteArray, int> materials;
};

}

QStringList NFbxFormat::GetSuffixes() const
{
    return { QStringLiteral("fbx") };
}

bool NFbxFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NFbxTree::IsMatch(file.Peek(0, NFbxTree::HEAD_SIZE));
    return isMatch;
}

NArchiveReaderPtr NFbxFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NFbxReader(file).Read();
    return reader;
}

}
