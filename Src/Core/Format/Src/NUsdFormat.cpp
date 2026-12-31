#include "NUsdFormat.h"

#include "NArchiveError.h"
#include "NModelFiles.h"
#include "NUsdLayer.h"

namespace NoAdZip
{

namespace
{

using NLayerPtr = std::shared_ptr<const NUsdLayer>;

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

// Values for the corners, such as the normals. They can be shared by all corners of a point, of a face, or of the mesh.
class NCornerValues final
{
public:
    NCornerValues(const NUsdPrim& prim, const QByteArray& name, const QByteArray& missing)
    {
        const NUsdProperty property = prim.properties.value(name);
        this->interpolation = property.interpolation.isEmpty() ? missing : property.interpolation;
        this->indices = prim.Read(name + ":indices").numbers;
    }

    [[nodiscard]] quint32 Find(size_t corner, size_t point, size_t face, size_t valueCount) const
    {
        size_t place = 0;
        if(this->interpolation == "faceVarying")
        {
            place = corner;
        }
        else if(this->interpolation == "vertex" || this->interpolation == "varying")
        {
            place = point;
        }
        else if(this->interpolation == "uniform")
        {
            place = face;
        }
        double index = static_cast<double>(place);
        if(!this->indices.empty())
        {
            index = place < this->indices.size() ? this->indices[place] : -1;
        }
        return index >= 0 && index < static_cast<double>(valueCount) ? static_cast<quint32>(index) : NModelMesh::NONE;
    }

private:
    QByteArray interpolation;
    std::vector<double> indices; // empty if each value is used once
};

// The name of the property with the places in the texture, or an empty name
[[nodiscard]] QByteArray FindCoords(const NUsdPrim& prim)
{
    QByteArray found;
    for(auto property = prim.properties.cbegin(); property != prim.properties.cend(); ++property)
    {
        const bool isCoord = property.key().startsWith("primvars:") && !property.key().endsWith(":indices") && (property->type.startsWith("texCoord2") || property->type == "float2[]");
        if(isCoord && (found.isEmpty() || property.key() == "primvars:st" || (found != "primvars:st" && property.key() < found)))
        {
            found = property.key();
        }
    }
    return found;
}

// parts: lists of faces that have a material of their own
struct NPart
{
    const NUsdPrim* prim = nullptr;
    int material = -1;
};

[[nodiscard]] NModelMeshPtr LoadMesh(const NUsdPrim& prim, int material, const std::vector<NPart>& parts)
{
    auto mesh = std::make_shared<NModelMesh>();
    mesh->points = Group<3>(prim.Read("points").numbers);
    const std::vector<double> sizes = prim.Read("faceVertexCounts").numbers;
    const std::vector<double> indices = prim.Read("faceVertexIndices").numbers;
    const QByteArray coordName = FindCoords(prim);
    const QByteArray normalName = prim.properties.contains("primvars:normals") ? "primvars:normals" : "normals";
    mesh->coords = Group<2>(prim.Read(coordName).numbers);
    mesh->normals = Group<3>(prim.Read(normalName).numbers);
    const NCornerValues coords(prim, coordName, "constant");
    const NCornerValues normals(prim, normalName, "vertex");
    const NUsdProperty colors = prim.properties.value("primvars:displayColor");
    if(colors.read != nullptr && (colors.interpolation == "vertex" || colors.interpolation == "varying"))
    {
        mesh->colors = Group<3>(colors.read().numbers);
        mesh->colors.resize(mesh->colors.size() == mesh->points.size() ? mesh->colors.size() : 0);
    }

    size_t corner = 0;
    for(size_t face = 0; face < sizes.size(); face++)
    {
        const double size = sizes[face];
        if(!(size >= 0 && size <= static_cast<double>(indices.size() - corner)))
        {
            ThrowDamaged();
        }
        for(const size_t end = corner + static_cast<size_t>(size); corner < end; corner++)
        {
            if(!(indices[corner] >= 0 && indices[corner] < static_cast<double>(mesh->points.size())))
            {
                ThrowDamaged();
            }
            const quint32 point = static_cast<quint32>(indices[corner]);
            mesh->corners.push_back({ point, coords.Find(corner, point, face, mesh->coords.size()), normals.Find(corner, point, face, mesh->normals.size()) });
        }
        mesh->faces.push_back({ corner, material }); // also empty ones, because the parts count them
    }
    for(const NPart& part : parts)
    {
        for(const double face : part.prim->Read("indices").numbers)
        {
            if(face >= 0 && face < static_cast<double>(mesh->faces.size()))
            {
                mesh->faces[static_cast<size_t>(face)].material = part.material;
            }
        }
    }
    size_t start = 0;
    const bool isTurned = prim.ReadText("orientation") == "leftHanded";
    std::erase_if(mesh->faces, [&start](const NModelMesh::NFace& face)
                  {
                      return face.end == std::exchange(start, face.end);
                  });
    start = 0;
    for(const NModelMesh::NFace& face : mesh->faces)
    {
        if(isTurned)
        {
            std::reverse(mesh->corners.begin() + static_cast<ptrdiff_t>(start), mesh->corners.begin() + static_cast<ptrdiff_t>(face.end));
        }
        start = face.end;
    }
    return mesh;
}

// One step of the place of a thing, such as "xformOp:rotateXYZ:first"
[[nodiscard]] NModelPlace ReadStep(const NUsdPrim& prim, const QByteArray& name)
{
    constexpr size_t AXES = 3;
    const QByteArray kind = name.split(':').value(1);
    const std::vector<double> numbers = prim.Read(name).numbers;
    NModelPlace place;
    if(kind == "transform" && numbers.size() >= place.cells.size())
    {
        std::copy_n(numbers.begin(), place.cells.size(), place.cells.begin());
    }
    else if(kind == "translate" && numbers.size() >= AXES)
    {
        place = NModelPlace::Move(numbers[0], numbers[1], numbers[2]);
    }
    else if(kind == "scale" && numbers.size() >= AXES)
    {
        place = NModelPlace::Scale(numbers[0], numbers[1], numbers[2]);
    }
    else if(kind == "orient" && numbers.size() > AXES)
    {
        place = NModelPlace::Turn(numbers[1], numbers[2], numbers[3], numbers[0]);
    }
    else if(kind.startsWith("rotate"))
    {
        // The letters say which axis comes first.
        const QByteArray axes = kind.mid(QByteArrayView("rotate").size());
        for(const char letter : axes)
        {
            const int axis = letter - 'X';
            const size_t index = axes.size() == 1 ? 0 : static_cast<size_t>(axis);
            if(axis >= 0 && axis < static_cast<int>(AXES) && index < numbers.size())
            {
                place = NModelPlace::TurnAxis(axis, numbers[index]) * place;
            }
        }
    }
    return place;
}

class NUsdReader final
{
public:
    NUsdReader(NPackedReader& reader, const NFileReaderPtr& file)
        : files(reader)
        , layer(std::make_shared<const NUsdLayer>(file))
    {
    }

    void Read()
    {
        const std::vector<NUsdPrim>& prims = this->layer->GetPrims();
        for(const NUsdPrim& prim : prims)
        {
            if(prim.type == "Material")
            {
                AddMaterial(prim);
            }
        }
        QHash<const NUsdPrim*, std::vector<NPart>> parts;
        for(const NUsdPrim& prim : prims)
        {
            if(prim.type == "GeomSubset" && prim.parent.has_value())
            {
                parts[&prims[*prim.parent]].push_back({ &prim, FindMaterial(prim) });
            }
        }
        this->places.reserve(prims.size());
        for(const NUsdPrim& prim : prims)
        {
            this->places.push_back(ReadPlace(prim));
            if(prim.properties.contains("points") && prim.properties.contains("faceVertexIndices"))
            {
                this->files.AddMesh(QString::fromUtf8(prim.name), [layer = this->layer, mesh = &prim, material = FindMaterial(prim), list = parts.value(&prim)]
                                    {
                                        NModelMeshPtr loaded = LoadMesh(*mesh, material, list);
                                        return loaded;
                                    },
                                    this->places.back());
            }
        }
        this->files.Finish();
    }

private:
    // Parents come first, so their places are known.
    [[nodiscard]] NModelPlace ReadPlace(const NUsdPrim& prim) const
    {
        NModelPlace place = prim.parent.has_value() ? this->places[*prim.parent] : NModelPlace();
        for(const QByteArray& step : prim.Read("xformOpOrder").texts)
        {
            constexpr QByteArrayView INVERT("!invert!");
            if(step == "!resetXformStack!")
            {
                place = NModelPlace();
            }
            else if(step.startsWith(INVERT))
            {
                place = place * ReadStep(prim, step.mid(INVERT.size())).Invert();
            }
            else
            {
                place = place * ReadStep(prim, step);
            }
        }
        return place;
    }

    // Things without a material have the one of the group that they are in.
    [[nodiscard]] int FindMaterial(const NUsdPrim& prim) const
    {
        const NUsdPrim* current = &prim;
        while(current != nullptr)
        {
            for(const QByteArray& target : current->properties.value("material:binding").targets)
            {
                return this->materials.value(target, -1);
            }
            current = current->parent.has_value() ? &this->layer->GetPrims()[*current->parent] : nullptr;
        }
        return -1;
    }

    // What a property of a shader is connected to
    [[nodiscard]] const NUsdPrim* FindSource(const NUsdPrim& prim, const QByteArray& property) const
    {
        const std::vector<QByteArray> targets = prim.properties.value(property).targets;
        const QByteArray target = targets.empty() ? QByteArray() : targets.front();
        const NUsdPrim* const source = this->layer->Find(target.left(target.lastIndexOf('.')));
        return source;
    }

    void AddMaterial(const NUsdPrim& prim)
    {
        constexpr int MAX_STEPS = 10;
        NModelMaterial material;
        material.name = QString::fromUtf8(prim.name);
        // The shader, which can be behind groups of nodes
        const NUsdPrim* shader = FindSource(prim, "outputs:surface");
        for(int step = 0; step < MAX_STEPS && shader != nullptr && shader->type == "NodeGraph"; step++)
        {
            shader = FindSource(*shader, "outputs:surface");
        }
        if(shader != nullptr)
        {
            const QByteArray color = "inputs:diffuseColor";
            const std::vector<double> numbers = shader->Read(color).numbers;
            if(numbers.size() >= material.color.size())
            {
                std::copy_n(numbers.begin(), material.color.size(), material.color.begin());
            }
            material.alpha = shader->ReadNumber("inputs:opacity", 1);
            const NUsdPrim* texture = FindSource(*shader, color);
            if(texture != nullptr)
            {
                QByteArray path = texture->ReadText("inputs:file");
                const NUsdPrim* const source = FindSource(*texture, "inputs:file"); // the material can name the file
                path = path.isEmpty() && source != nullptr ? source->ReadText("inputs:file") : path;
                material.texture = QString::fromUtf8(path).section(QLatin1Char('/'), -1);
            }
        }
        this->materials.insert(prim.path, this->files.AddMaterial(std::move(material)));
    }

    NModelFiles files;
    NLayerPtr layer;
    QHash<QByteArray, int> materials;
    std::vector<NModelPlace> places;
};

}

QStringList NUsdFormat::GetSuffixes() const
{
    return { QStringLiteral("usd"), QStringLiteral("usdc"), QStringLiteral("usda") };
}

bool NUsdFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NUsdLayer::IsMatch(file.Peek(0, NUsdLayer::HEAD_SIZE));
    return isMatch;
}

NArchiveReaderPtr NUsdFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    Append(*reader, file);
    return reader;
}

void NUsdFormat::Append(NPackedReader& reader, const NFileReaderPtr& file)
{
    NUsdReader(reader, file).Read();
}

}
