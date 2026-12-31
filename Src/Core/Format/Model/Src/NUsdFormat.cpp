#include "NUsdFormat.h"

#include <QFileInfo>

#include "NArchiveError.h"
#include "NModelFiles.h"
#include "NModelShapes.h"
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

// The shapes that are only described by their sizes. Returns nullptr for everything else.
[[nodiscard]] NModelMeshPtr MakeShape(const NUsdPrim& prim)
{
    std::optional<NModelMesh> mesh;
    double height = 2;
    double radius = 1;
    const auto readSizes = [&prim, &height, &radius](double usualRadius, double usualHeight)
    {
        radius = prim.ReadNumber("radius", usualRadius);
        height = prim.ReadNumber("height", usualHeight);
    };
    if(prim.type == "Cube")
    {
        const double size = prim.ReadNumber("size", 2);
        mesh = NModelShapes::MakeBox(size, size, size);
    }
    else if(prim.type == "Sphere")
    {
        readSizes(1, 0);
        mesh = NModelShapes::MakeSphere(radius);
    }
    else if(prim.type == "Cylinder" || prim.type == "Cone")
    {
        readSizes(1, 2);
        mesh = NModelShapes::MakeCylinder(prim.type == "Cone" ? 0 : radius, radius, height);
    }
    else if(prim.type == "Capsule")
    {
        readSizes(0.5, 1);
        mesh = NModelShapes::MakeCapsule(radius, height);
    }
    else if(prim.type == "Plane")
    {
        mesh = NModelShapes::MakePlane(prim.ReadNumber("width", 2), prim.ReadNumber("length", 2));
    }
    if(!mesh.has_value())
    {
        return nullptr;
    }
    // They stand along the Y axis, but here the Z axis is the usual one.
    const QByteArray axis = prim.ReadText("axis");
    if(axis != "Y")
    {
        const NModelPlace turn = axis == "X" ? NModelPlace::TurnAxis(2, -90) : NModelPlace::TurnAxis(0, 90);
        for(std::array<float, 3>& point : mesh->points)
        {
            const std::array<double, 3> mapped = turn.MapPoint(point[0], point[1], point[2]);
            std::ranges::transform(mapped, point.begin(), [](double value)
                                   {
                                       return static_cast<float>(value);
                                   });
        }
    }
    return std::make_shared<const NModelMesh>(std::move(*mesh));
}

[[nodiscard]] QString GetFolder(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash + 1);
}

class NUsdReader final
{
public:
    NUsdReader(NPackedReader& reader, const NUsdFormat::NOpenFile& openFile)
        : files(reader)
        , openFile(openFile)
    {
    }

    void Read(const NFileReaderPtr& file, const QString& path)
    {
        const auto scene = std::make_shared<const NUsdLayer>(file);
        this->layers.insert(path, scene);
        AddLayer({ scene, GetFolder(path) }, {}, {});
        this->files.Finish();
    }

private:
    struct NSource
    {
        NLayerPtr layer;
        QString folder; // where the names of its files start
    };
    struct NParent
    {
        NModelPlace place;
        int material = -1;
        bool hasPlace = false; // the thing that links to another one says where that is
        int depth = 0;
    };

    // Adds the thing with this path and everything below it, or the whole scene.
    void AddLayer(const NSource& source, const QByteArray& top, const NParent& parent)
    {
        constexpr int MAX_DEPTH = 32;
        constexpr size_t MAX_COUNT = 1'000'000;
        const std::vector<NUsdPrim>& prims = source.layer->GetPrims();
        this->primCount += prims.size();
        if(parent.depth > MAX_DEPTH || this->primCount > MAX_COUNT) // links can go around in circles
        {
            this->files.KeepError(NArchiveError(NArchiveErrorKind::DAMAGED));
            return;
        }
        if(top.isEmpty())
        {
            for(const QByteArray& file : source.layer->GetFiles())
            {
                AddLink(source, { file, {} }, parent, true);
            }
        }
        const auto isInside = [&top](const NUsdPrim& prim)
        {
            return top.isEmpty() ? !prim.isPattern : prim.path == top || (prim.path.startsWith(top) && prim.path.at(top.size()) == '/');
        };
        for(const NUsdPrim& prim : prims)
        {
            if(prim.type == "Material" && isInside(prim) && !this->materials.contains(&prim))
            {
                AddMaterial(*source.layer, prim);
            }
        }
        QHash<const NUsdPrim*, std::vector<NPart>> parts;
        for(const NUsdPrim& prim : prims)
        {
            if(prim.type == "GeomSubset" && prim.parent.has_value() && isInside(prim))
            {
                parts[&prims[*prim.parent]].push_back({ &prim, FindMaterial(*source.layer, prim, parent.material) });
            }
        }
        // Parents come first, so their places are known.
        QHash<size_t, NModelPlace> places;
        for(size_t number = 0; number < prims.size(); number++)
        {
            const NUsdPrim& prim = prims[number];
            if(!isInside(prim))
            {
                continue;
            }
            const bool isTop = prim.path == top;
            const NModelPlace above = !isTop && prim.parent.has_value() ? places.value(*prim.parent) : parent.place;
            const NModelPlace place = isTop && parent.hasPlace ? above : ReadPlace(prim, above);
            places.insert(number, place);
            const int material = FindMaterial(*source.layer, prim, parent.material);
            AddMesh(source, prim, material, parts.value(&prim), place);
            for(const NUsdLink& link : prim.links)
            {
                AddLink(source, link, { place, material, prim.properties.contains("xformOpOrder"), parent.depth + 1 }, false);
            }
        }
    }

    void AddMesh(const NSource& source, const NUsdPrim& prim, int material, const std::vector<NPart>& parts, const NModelPlace& place)
    {
        const QString name = QString::fromUtf8(prim.name);
        if(prim.properties.contains("points") && prim.properties.contains("faceVertexIndices"))
        {
            this->files.AddMesh(name, [layer = source.layer, mesh = &prim, material, parts]
                                {
                                    NModelMeshPtr loaded = LoadMesh(*mesh, material, parts);
                                    return loaded;
                                },
                                place);
        }
        else if(const NModelMeshPtr shape = MakeShape(prim); shape != nullptr)
        {
            NModelMesh mesh = *shape;
            for(NModelMesh::NFace& face : mesh.faces)
            {
                face.material = material;
            }
            this->files.AddMesh(name, std::move(mesh), place);
        }
    }

    // isWhole: the whole file, not only its main thing
    void AddLink(const NSource& source, const NUsdLink& link, const NParent& parent, bool isWhole)
    {
        NSource target = source;
        if(!link.file.isEmpty())
        {
            const QString path = CleanPath(source.folder + QString::fromUtf8(link.file));
            if(!this->layers.contains(path))
            {
                this->layers.insert(path, OpenLayer(path));
            }
            target = { this->layers.value(path), GetFolder(path) };
            if(target.layer == nullptr)
            {
                return;
            }
        }
        QByteArray top = link.path;
        if(top.isEmpty() && !isWhole)
        {
            top = target.layer->GetMainPath();
        }
        AddLayer(target, top == "/" ? QByteArray() : top, { parent.place, parent.material, parent.hasPlace, parent.depth + (isWhole ? 1 : 0) });
    }

    // Returns nullptr if there is no such file, because the rest of the scene is still useful.
    [[nodiscard]] NLayerPtr OpenLayer(const QString& path)
    {
        NLayerPtr opened;
        try
        {
            const NFileReaderPtr file = this->openFile(path);
            if(file != nullptr && NUsdLayer::IsMatch(file->Peek(0, NUsdLayer::HEAD_SIZE)))
            {
                opened = std::make_shared<const NUsdLayer>(file);
            }
        }
        catch(const NArchiveError& error)
        {
            this->files.KeepError(error);
        }
        return opened;
    }

    // Removes steps like "./" and "../".
    [[nodiscard]] static QString CleanPath(const QString& path)
    {
        QStringList parts;
        for(const QString& part : QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')).split(QLatin1Char('/'), Qt::SkipEmptyParts))
        {
            if(part == QLatin1StringView(".."))
            {
                parts.resize(std::max<qsizetype>(parts.size() - 1, 0));
            }
            else if(part != QLatin1StringView("."))
            {
                parts.push_back(part);
            }
        }
        const QString clean = parts.join(QLatin1Char('/'));
        return clean;
    }

    [[nodiscard]] static NModelPlace ReadPlace(const NUsdPrim& prim, NModelPlace place)
    {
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
    [[nodiscard]] int FindMaterial(const NUsdLayer& layer, const NUsdPrim& prim, int missing) const
    {
        const NUsdPrim* current = &prim;
        while(current != nullptr)
        {
            for(const QByteArray& target : current->properties.value("material:binding").targets)
            {
                return this->materials.value(layer.Find(target), missing);
            }
            current = current->parent.has_value() ? &layer.GetPrims()[*current->parent] : nullptr;
        }
        return missing;
    }

    // What a property of a shader is connected to
    [[nodiscard]] static const NUsdPrim* FindSource(const NUsdLayer& layer, const NUsdPrim& prim, const QByteArray& property)
    {
        const std::vector<QByteArray> targets = prim.properties.value(property).targets;
        const QByteArray target = targets.empty() ? QByteArray() : targets.front();
        const NUsdPrim* const source = layer.Find(target.left(target.lastIndexOf('.')));
        return source;
    }

    void AddMaterial(const NUsdLayer& layer, const NUsdPrim& prim)
    {
        constexpr int MAX_STEPS = 10;
        NModelMaterial material;
        material.name = QString::fromUtf8(prim.name);
        // The shader, which can be behind groups of nodes
        const NUsdPrim* shader = FindSource(layer, prim, "outputs:surface");
        for(int step = 0; step < MAX_STEPS && shader != nullptr && shader->type == "NodeGraph"; step++)
        {
            shader = FindSource(layer, *shader, "outputs:surface");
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
            const NUsdPrim* texture = FindSource(layer, *shader, color);
            if(texture != nullptr)
            {
                QByteArray path = texture->ReadText("inputs:file");
                const NUsdPrim* const source = FindSource(layer, *texture, "inputs:file"); // the material can name the file
                path = path.isEmpty() && source != nullptr ? source->ReadText("inputs:file") : path;
                material.texture = QString::fromUtf8(path).section(QLatin1Char('/'), -1);
            }
        }
        this->materials.insert(&prim, this->files.AddMaterial(std::move(material)));
    }

    NModelFiles files;
    NUsdFormat::NOpenFile openFile;
    QHash<QString, NLayerPtr> layers; // by path, nullptr for missing ones
    QHash<const NUsdPrim*, int> materials;
    size_t primCount = 0;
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
    // Files in the same folder and in the folders below
    const QFileInfo own(file->GetPath());
    Append(*reader, file, own.fileName(), [folder = own.path()](const QString& path)
           {
               const QString full = folder + QLatin1Char('/') + path;
               const NFileReaderPtr opened = QFileInfo(full).isFile() ? std::make_shared<NFileReader>(full) : nullptr;
               return opened;
           });
    return reader;
}

void NUsdFormat::Append(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NOpenFile& openFile)
{
    NUsdReader(reader, openFile).Read(file, path);
}

}
