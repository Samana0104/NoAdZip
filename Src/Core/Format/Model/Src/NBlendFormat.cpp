#include "NBlendFormat.h"

#include "NBlendFile.h"
#include "NDocumentFiles.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NModelFiles.h"
#include "NStreamFormat.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

namespace
{

using NBlendPtr = std::shared_ptr<const NBlendFile>;

[[nodiscard]] quint32 ToIndex(qint64 value)
{
    if(value < 0 || value >= NModelMesh::NONE)
    {
        ThrowDamaged();
    }
    return static_cast<quint32>(value);
}

// Reads the shape of a mesh. Each version of Blender keeps it in another place, and the newest one that is there counts.
class NMeshLoader final
{
public:
    NMeshLoader(const NBlendFile& file, const NBlendItem& mesh)
        : file(file)
        , mesh(mesh)
    {
    }

    [[nodiscard]] NModelMeshPtr Load()
    {
        ReadPoints();
        const size_t cornerCount = ReadCorners();
        const bool hasFaces = cornerCount > 0 && ReadFaces(cornerCount);
        if(!hasFaces)
        {
            this->result->corners.clear();
            ReadOldFaces();
        }
        return std::move(this->result);
    }

private:
    // The kinds of layers in CustomData
    enum class NLayerKind
    {
        POINTS = 0,
        OLD_COORDS = 5,
        INTEGERS = 11,
        COORDS = 16,
        FACES = 25,
        CORNERS = 26,
        VECTORS = 48,
        PAIRS = 49
    };
    // The kinds and places of the layers in AttributeStorage
    enum class NAttributeKind
    {
        INTEGERS = 3,
        PAIRS = 6,
        VECTORS = 7
    };
    enum class NDomain
    {
        POINT = 0,
        FACE = 2,
        CORNER = 3
    };

    // name: may be empty for the first layer that Blender does not use for itself. Returns 0 if there is none.
    [[nodiscard]] std::pair<quint64, NBlendItem> FindLayer(const QByteArray& list, NLayerKind kind, const QByteArray& name) const
    {
        const NBlendItem data = this->file.ReadPart(this->mesh, list);
        const int count = data.GetInteger("totlayer");
        for(int number = 0; number < count; number++)
        {
            const NBlendItem layer = this->file.Read(data.GetPointer("layers"), this->mesh, static_cast<size_t>(number));
            if(layer.IsEmpty())
            {
                break;
            }
            const QByteArray layerName = layer.GetText("name");
            const bool isWanted = name.isEmpty() ? !layerName.startsWith('.') : layerName == name;
            if(layer.GetInteger("type") == static_cast<int>(kind) && isWanted && layer.GetPointer("data") != 0)
            {
                return { layer.GetPointer("data"), layer };
            }
        }
        return {};
    }

    [[nodiscard]] std::pair<quint64, NBlendItem> FindAttribute(NDomain domain, NAttributeKind kind, const QByteArray& name) const
    {
        const NBlendItem storage = this->file.ReadPart(this->mesh, "attribute_storage");
        const int count = storage.GetInteger("dna_attributes_num");
        for(int number = 0; number < count; number++)
        {
            const NBlendItem attribute = this->file.Read(storage.GetPointer("dna_attributes"), this->mesh, static_cast<size_t>(number));
            if(attribute.IsEmpty())
            {
                break;
            }
            if(attribute.GetInteger("domain") != static_cast<int>(domain) || attribute.GetInteger("data_type") != static_cast<int>(kind) || attribute.GetInteger("storage_type") != 0)
            {
                continue;
            }
            const QByteArray attributeName = ReadText(attribute.GetPointer("name"));
            if(name.isEmpty() ? !attributeName.startsWith('.') : attributeName == name)
            {
                const NBlendItem data = this->file.Read(attribute.GetPointer("data"), this->mesh);
                return { data.GetPointer("data"), data };
            }
        }
        return {};
    }

    [[nodiscard]] QByteArray ReadText(quint64 pointer) const
    {
        const std::optional<NExtent> data = this->file.FindData(pointer, this->mesh);
        constexpr quint64 MAX_SIZE = 1024;
        QByteArray text;
        if(data.has_value())
        {
            text = this->file.GetFile()->ReadBlock(data->offset, std::min(data->size, MAX_SIZE));
            text = text.left(text.indexOf('\0') < 0 ? text.size() : text.indexOf('\0'));
        }
        return text;
    }

    [[nodiscard]] NBlendColumn ReadValues(const std::pair<quint64, NBlendItem>& layer, NBlendNumber number, size_t groupSize) const
    {
        NBlendColumn column;
        if(layer.first != 0)
        {
            column = this->file.ReadColumn(layer.first, this->mesh, number, groupSize);
        }
        return column;
    }

    [[nodiscard]] size_t GetCount(const QByteArray& field) const
    {
        return static_cast<size_t>(std::max(this->mesh.GetInteger(field), 0));
    }

    void ReadPoints()
    {
        constexpr size_t AXES = 3;
        const size_t count = GetCount("totvert");
        NBlendColumn places = ReadValues(FindAttribute(NDomain::POINT, NAttributeKind::VECTORS, "position"), NBlendNumber::FLOAT, AXES);
        if(places.GetCount() < count)
        {
            places = ReadValues(FindLayer("vdata", NLayerKind::VECTORS, "position"), NBlendNumber::FLOAT, AXES);
        }
        if(places.GetCount() < count)
        {
            const quint64 layer = FindLayer("vdata", NLayerKind::POINTS, {}).first;
            places = this->file.ReadColumn(layer != 0 ? layer : this->mesh.GetPointer("mvert"), this->mesh, "MVert", "co");
        }
        if(places.GetCount() < count)
        {
            ThrowDamaged();
        }
        this->result->points.resize(count);
        for(size_t row = 0; row < count; row++)
        {
            for(size_t axis = 0; axis < AXES; axis++)
            {
                this->result->points[row][axis] = static_cast<float>(places.Get(row, axis));
            }
        }
    }

    size_t ReadCorners()
    {
        const size_t count = GetCount("totloop");
        NBlendColumn points = ReadValues(FindAttribute(NDomain::CORNER, NAttributeKind::INTEGERS, ".corner_vert"), NBlendNumber::INT32, 1);
        if(points.GetCount() < count)
        {
            points = ReadValues(FindLayer("ldata", NLayerKind::INTEGERS, ".corner_vert"), NBlendNumber::INT32, 1);
        }
        if(points.GetCount() < count)
        {
            const quint64 layer = FindLayer("ldata", NLayerKind::CORNERS, {}).first;
            points = this->file.ReadColumn(layer != 0 ? layer : this->mesh.GetPointer("mloop"), this->mesh, "MLoop", "v");
        }
        if(points.GetCount() < count)
        {
            return 0;
        }
        constexpr size_t AXES = 2;
        NBlendColumn coords = ReadValues(FindAttribute(NDomain::CORNER, NAttributeKind::PAIRS, {}), NBlendNumber::FLOAT, AXES);
        if(coords.GetCount() < count)
        {
            coords = ReadValues(FindLayer("ldata", NLayerKind::PAIRS, {}), NBlendNumber::FLOAT, AXES);
        }
        if(coords.GetCount() < count)
        {
            coords = this->file.ReadColumn(FindLayer("ldata", NLayerKind::COORDS, {}).first, this->mesh, "MLoopUV", "uv");
        }
        const bool hasCoords = coords.GetCount() >= count;
        this->result->corners.resize(count);
        this->result->coords.resize(hasCoords ? count : 0);
        for(size_t row = 0; row < count; row++)
        {
            NModelMesh::NCorner& corner = this->result->corners[row];
            corner.point = ToIndex(points.GetInteger(row));
            if(hasCoords)
            {
                corner.coord = ToIndex(static_cast<qint64>(row));
                this->result->coords[row] = { static_cast<float>(coords.Get(row, 0)), static_cast<float>(coords.Get(row, 1)) };
            }
        }
        return count;
    }

    // The corners are in the order of the faces, except in damaged files.
    [[nodiscard]] bool ReadFaces(size_t cornerCount)
    {
        const size_t count = GetCount("totpoly");
        NBlendColumn materials = ReadValues(FindAttribute(NDomain::FACE, NAttributeKind::INTEGERS, "material_index"), NBlendNumber::INT32, 1);
        if(materials.GetCount() < count)
        {
            materials = ReadValues(FindLayer("pdata", NLayerKind::INTEGERS, "material_index"), NBlendNumber::INT32, 1);
        }
        const NBlendColumn starts = this->file.ReadColumn(this->mesh.GetPointer("poly_offset_indices"), this->mesh, NBlendNumber::INT32, 1);
        const quint64 layer = FindLayer("pdata", NLayerKind::FACES, {}).first;
        const quint64 oldFaces = layer != 0 ? layer : this->mesh.GetPointer("mpoly");
        NBlendColumn oldStarts;
        NBlendColumn oldSizes;
        const bool isNew = starts.GetCount() > count;
        if(!isNew)
        {
            oldStarts = this->file.ReadColumn(oldFaces, this->mesh, "MPoly", "loopstart");
            oldSizes = this->file.ReadColumn(oldFaces, this->mesh, "MPoly", "totloop");
            if(oldStarts.GetCount() < count || oldSizes.GetCount() < count)
            {
                return false;
            }
        }
        if(materials.GetCount() < count)
        {
            materials = this->file.ReadColumn(oldFaces, this->mesh, "MPoly", "mat_nr");
        }
        const bool hasMaterials = materials.GetCount() >= count;
        const std::vector<NModelMesh::NCorner> corners = std::exchange(this->result->corners, {});
        for(size_t row = 0; row < count; row++)
        {
            const qint64 start = isNew ? starts.GetInteger(row) : oldStarts.GetInteger(row);
            const qint64 end = isNew ? starts.GetInteger(row + 1) : start + oldSizes.GetInteger(row);
            // Faces that share corners would let a small file ask for a large one.
            if(start < 0 || end < start || end > static_cast<qint64>(cornerCount) || this->result->corners.size() + static_cast<size_t>(end - start) > cornerCount)
            {
                ThrowDamaged();
            }
            this->result->corners.insert(this->result->corners.end(), corners.begin() + start, corners.begin() + end);
            this->result->EndFace(hasMaterials ? static_cast<int>(materials.GetInteger(row)) : 0);
        }
        return true;
    }

    // Until version 2.62, faces had three or four corners.
    void ReadOldFaces()
    {
        constexpr size_t MAX_CORNERS = 4;
        const size_t count = GetCount("totface");
        const quint64 faces = this->mesh.GetPointer("mface");
        const std::array<QByteArray, MAX_CORNERS> names{ "v1", "v2", "v3", "v4" };
        std::array<NBlendColumn, MAX_CORNERS> points;
        for(size_t corner = 0; corner < MAX_CORNERS; corner++)
        {
            points[corner] = this->file.ReadColumn(faces, this->mesh, "MFace", names[corner]);
        }
        if(points.front().GetCount() < count)
        {
            ThrowDamaged();
        }
        const NBlendColumn materials = this->file.ReadColumn(faces, this->mesh, "MFace", "mat_nr");
        const quint64 layer = FindLayer("fdata", NLayerKind::OLD_COORDS, {}).first;
        NBlendColumn coords = this->file.ReadColumn(layer != 0 ? layer : this->mesh.GetPointer("mtface"), this->mesh, "MTFace", "uv");
        if(coords.GetCount() < count)
        {
            coords = this->file.ReadColumn(this->mesh.GetPointer("tface"), this->mesh, "TFace", "uv");
        }
        const bool hasCoords = coords.GetCount() >= count;
        this->result->coords.clear();
        for(size_t row = 0; row < count; row++)
        {
            // Zero means that there is no such corner. Point 0 is never the third or fourth corner.
            const bool hasThree = points[2].GetInteger(row) != 0;
            const size_t size = !hasThree ? 2 : points[3].GetInteger(row) != 0 ? MAX_CORNERS
                                                                               : 3;
            for(size_t corner = 0; corner < size; corner++)
            {
                NModelMesh::NCorner added;
                added.point = ToIndex(points[corner].GetInteger(row));
                if(hasCoords)
                {
                    added.coord = ToIndex(static_cast<qint64>(this->result->coords.size()));
                    this->result->coords.push_back({ static_cast<float>(coords.Get(row, corner * 2)), static_cast<float>(coords.Get(row, corner * 2 + 1)) });
                }
                this->result->corners.push_back(added);
            }
            this->result->EndFace(static_cast<int>(materials.GetInteger(row)));
        }
    }

    const NBlendFile& file;
    const NBlendItem& mesh;
    std::shared_ptr<NModelMesh> result = std::make_shared<NModelMesh>();
};

[[nodiscard]] NModelPlace ReadMatrix(const NBlendItem& item, const QByteArray& field)
{
    NModelPlace place;
    for(size_t cell = 0; cell < place.cells.size(); cell++)
    {
        place.cells[cell] = item.GetNumber(field, cell);
    }
    return place;
}

[[nodiscard]] std::array<double, 3> ReadVector(const NBlendItem& item, const QByteArray& field, double missing)
{
    std::array<double, 3> vector{ missing, missing, missing };
    if(item.Contains(field))
    {
        for(size_t axis = 0; axis < vector.size(); axis++)
        {
            vector[axis] = item.GetNumber(field, axis);
        }
    }
    return vector;
}

// prefix: "d" for the second turn that is added to the first one
[[nodiscard]] NModelPlace ReadTurn(const NBlendItem& object, const QByteArray& prefix)
{
    constexpr int BY_AXIS = -1;
    const int mode = object.Contains("rotmode") ? object.GetInteger("rotmode") : 1;
    NModelPlace turn;
    if(mode == 0)
    {
        const QByteArray name = prefix + "quat"; // starts with w
        turn = NModelPlace::Turn(object.GetNumber(name, 1), object.GetNumber(name, 2), object.GetNumber(name, 3), object.GetNumber(name, 0));
    }
    else if(mode == BY_AXIS)
    {
        std::array<double, 3> axis = ReadVector(object, prefix.isEmpty() ? QByteArray("rotAxis") : QByteArray("drotAxis"), 0);
        const double half = object.GetNumber(prefix.isEmpty() ? QByteArray("rotAngle") : QByteArray("drotAngle")) / 2;
        const double length = std::hypot(axis[0], axis[1], axis[2]);
        const double scale = length > 0 ? std::sin(half) / length : 0;
        turn = NModelPlace::Turn(axis[0] * scale, axis[1] * scale, axis[2] * scale, std::cos(half));
    }
    else
    {
        static constexpr std::array<std::array<int, 3>, 6> ORDERS{ { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } } };
        const std::array<double, 3> angles = ReadVector(object, prefix + "rot", 0);
        for(const int axis : ORDERS[mode >= 1 && mode <= static_cast<int>(ORDERS.size()) ? static_cast<size_t>(mode) - 1 : 0])
        {
            turn = NModelPlace::TurnAxis(axis, angles[static_cast<size_t>(axis)] * 180 / std::numbers::pi) * turn;
        }
    }
    return turn;
}

class NBlendReader final
{
public:
    explicit NBlendReader(const NFileReaderPtr& file)
        : file(std::make_shared<const NBlendFile>(file))
        , items(this->file->ReadNamed())
    {
        for(size_t number = 0; number < this->items.size(); number++)
        {
            this->numbers.insert(this->items[number].GetBlock(), number);
        }
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        const QByteArray preview = this->file->ReadPreview();
        if(!preview.isEmpty())
        {
            this->files.AddText(QStringLiteral("thumbnail.png"), preview);
        }
        for(const NBlendItem& item : this->items)
        {
            AddPacked(item);
        }
        for(const NBlendItem& item : this->items)
        {
            if(item.GetType() == "Material")
            {
                this->materials.insert(item.GetBlock(), AddMaterial(item));
            }
        }
        AddMeshes();
        this->files.Finish();
        this->files.AddText(QStringLiteral("contents.txt"), MakeList());
        return std::move(this->reader);
    }

private:
    using NNodeLinks = QHash<quint64, std::vector<std::pair<quint64, quint64>>>; // node -> its sockets and the nodes that lead there

    [[nodiscard]] QByteArray GetName(const NBlendItem& item) const
    {
        constexpr qsizetype CODE_SIZE = 2;
        const QByteArray name = this->file->ReadPart(item, "id").GetText("name").mid(CODE_SIZE);
        return name;
    }

    // The thing that a pointer means, or nullptr
    [[nodiscard]] const NBlendItem* FindNamed(quint64 pointer) const
    {
        const std::optional<size_t> block = this->file->FindNamed(pointer);
        return block.has_value() ? &this->items[this->numbers.value(*block)] : nullptr;
    }

    // The data of a PackedFile structure
    [[nodiscard]] std::optional<NExtent> FindPacked(quint64 pointer, const NBlendItem& owner) const
    {
        const NBlendItem packed = this->file->Read(pointer, owner);
        std::optional<NExtent> data = this->file->FindData(packed.GetPointer("data"), owner);
        if(data.has_value())
        {
            data->size = std::min(data->size, static_cast<quint64>(std::max(packed.GetInteger("size"), 0)));
        }
        return data;
    }

    void AddPacked(const NBlendItem& item)
    {
        const QByteArray type = item.GetType();
        if(type == "Text")
        {
            AddScript(item);
        }
        const QByteArray stored = item.GetText(item.Contains("filepath") ? "filepath" : "name");
        QString name = QString::fromUtf8(stored).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
        name = name.isEmpty() ? QString::fromUtf8(GetName(item)) : name;
        const std::optional<NExtent> data = FindPacked(item.GetPointer("packedfile"), item);
        if(type == "Image")
        {
            QString path = data.has_value() ? this->files.AddTexture(name, this->file->GetFile(), *data) : QString();
            for(const NBlendItem& part : this->file->ReadList(item, "packedfiles"))
            {
                const std::optional<NExtent> picture = FindPacked(part.GetPointer("packedfile"), item);
                if(picture.has_value() && (!data.has_value() || picture->offset != data->offset))
                {
                    const QString added = this->files.AddTexture(name, this->file->GetFile(), *picture);
                    path = path.isEmpty() ? added : path;
                }
            }
            this->pictures.insert(item.GetBlock(), path.isEmpty() ? name : path);
        }
        else if(data.has_value())
        {
            static const QHash<QByteArray, QString> FOLDERS{ { "bSound", QStringLiteral("sounds/") }, { "VFont", QStringLiteral("fonts/") }, { "Library", QStringLiteral("libraries/") }, { "Volume", QStringLiteral("volumes/") } };
            this->files.AddData(NGamePack::CleanPath(FOLDERS.value(type, QStringLiteral("files/")) + name), this->file->GetFile(), *data);
        }
    }

    void AddScript(const NBlendItem& item)
    {
        QByteArray text;
        for(const NBlendItem& line : this->file->ReadList(item, "lines"))
        {
            const std::optional<NExtent> data = this->file->FindData(line.GetPointer("line"), item);
            if(data.has_value())
            {
                // Several lines can mean the same data in a damaged file.
                if(static_cast<quint64>(text.size()) + data->size > this->file->GetFile()->GetSize())
                {
                    ThrowDamaged();
                }
                const QByteArray letters = this->file->GetFile()->ReadBlock(data->offset, data->size);
                text += letters.left(letters.indexOf('\0') < 0 ? letters.size() : letters.indexOf('\0'));
            }
            text += '\n';
        }
        const QString name = NGamePack::CleanPath(GetName(item)).section(QLatin1Char('/'), -1);
        this->files.AddText(QStringLiteral("texts/") + name + (name.contains(QLatin1Char('.')) ? QString() : QStringLiteral(".txt")), text);
    }

    [[nodiscard]] QString FindPicture(quint64 pointer) const
    {
        const std::optional<size_t> block = this->file->FindNamed(pointer);
        return block.has_value() ? this->pictures.value(*block) : QString();
    }

    [[nodiscard]] int AddMaterial(const NBlendItem& item)
    {
        NModelMaterial material;
        material.name = QString::fromUtf8(GetName(item));
        material.color = { item.GetNumber("r"), item.GetNumber("g"), item.GetNumber("b") };
        const QByteArray alpha = item.Contains("a") ? "a" : "alpha";
        material.alpha = item.Contains(alpha) ? item.GetNumber(alpha) : 1;
        if(item.GetInteger("use_nodes") != 0 || !item.Contains("mtex"))
        {
            ReadNodes(item, material);
        }
        // Textures of the renderer in older versions
        constexpr size_t MAX_TEXTURES = 18;
        constexpr int TO_COLOR = 1;
        for(size_t number = 0; number < MAX_TEXTURES && material.texture.isEmpty(); number++)
        {
            const NBlendItem use = this->file->Read(item.GetPointer("mtex", number), item);
            const NBlendItem* const texture = FindNamed(use.GetPointer("tex"));
            if(texture != nullptr && (use.GetInteger("mapto") & TO_COLOR) != 0)
            {
                material.texture = FindPicture(texture->GetPointer("ima"));
            }
        }
        const int number = this->files.AddMaterial(std::move(material));
        return number;
    }

    // Looks for what gives the surface its color.
    void ReadNodes(const NBlendItem& item, NModelMaterial& material) const
    {
        const NBlendItem tree = this->file->Read(item.GetPointer("nodetree"), item);
        NNodeLinks links;
        for(const NBlendItem& link : this->file->ReadList(tree, "links"))
        {
            links[link.GetPointer("tonode")].emplace_back(link.GetPointer("tosock"), link.GetPointer("fromnode"));
        }
        for(const NBlendItem& node : this->file->ReadList(tree, "nodes"))
        {
            const QByteArray type = node.GetText("idname");
            if(!type.startsWith("ShaderNodeBsdf") && type != "ShaderNodeEmission")
            {
                continue;
            }
            // The first socket of these nodes is the color.
            const quint64 color = this->file->ReadPart(node, "inputs").GetPointer("first");
            const NBlendItem value = this->file->Read(this->file->Read(color, tree).GetPointer("default_value"), tree);
            if(value.Contains("value"))
            {
                material.color = ReadVector(value, "value", 0);
            }
            for(const auto& [socket, source] : links.value(this->file->GetPointer(node)))
            {
                if(socket == color)
                {
                    material.texture = FindNodePicture(tree, source, links);
                }
            }
            if(!material.texture.isEmpty() || type == "ShaderNodeBsdfPrincipled")
            {
                break;
            }
        }
    }

    // The first picture on the way to a node
    [[nodiscard]] QString FindNodePicture(const NBlendItem& tree, quint64 start, const NNodeLinks& links) const
    {
        std::vector<quint64> open{ start };
        QSet<quint64> seen{ start };
        QString picture;
        for(size_t index = 0; index < open.size() && picture.isEmpty(); index++)
        {
            const quint64 pointer = open[index];
            picture = FindPicture(this->file->Read(pointer, tree).GetPointer("id"));
            for(const auto& [socket, source] : links.value(pointer))
            {
                if(!seen.contains(source))
                {
                    seen.insert(source);
                    open.push_back(source);
                }
            }
        }
        return picture;
    }

    void AddMeshes()
    {
        constexpr int MESH = 1;
        QSet<size_t> used;
        for(const NBlendItem& object : this->items)
        {
            if(object.GetType() != "Object" || object.GetInteger("type") != MESH)
            {
                continue;
            }
            const NBlendItem* const mesh = FindNamed(object.GetPointer("data"));
            if(mesh != nullptr && mesh->GetType() == "Mesh")
            {
                used.insert(mesh->GetBlock());
                AddMesh(QString::fromUtf8(GetName(object)), *mesh, GetPlace(object), FindMaterials(object, *mesh));
            }
        }
        for(const NBlendItem& mesh : this->items)
        {
            if(mesh.GetType() == "Mesh" && !used.contains(mesh.GetBlock()))
            {
                AddMesh(QString::fromUtf8(GetName(mesh)), mesh, {}, FindMaterials({}, mesh));
            }
        }
    }

    void AddMesh(const QString& name, const NBlendItem& mesh, const NModelPlace& place, std::vector<int> used)
    {
        if(mesh.GetInteger("totvert") <= 0)
        {
            return;
        }
        this->files.AddMesh(name, [file = this->file, mesh]
                            {
                                NModelMeshPtr loaded = NMeshLoader(*file, mesh).Load();
                                return loaded;
                            },
                            place, std::move(used));
    }

    // Materials belong to the mesh, but an object can replace them.
    [[nodiscard]] std::vector<int> FindMaterials(const NBlendItem& object, const NBlendItem& mesh) const
    {
        std::vector<quint64> pointers = this->file->ReadPointers(mesh.GetPointer("mat"), mesh);
        const std::vector<quint64> replaced = object.IsEmpty() ? std::vector<quint64>() : this->file->ReadPointers(object.GetPointer("mat"), object);
        const NBlendColumn isReplaced = object.IsEmpty() ? NBlendColumn() : this->file->ReadColumn(object.GetPointer("matbits"), object, NBlendNumber::INT8, 1);
        pointers.resize(std::max(pointers.size(), replaced.size()));
        std::vector<int> found;
        for(size_t number = 0; number < pointers.size(); number++)
        {
            const bool isOwn = number < replaced.size() && replaced[number] != 0 && ((number < isReplaced.GetCount() && isReplaced.GetInteger(number) != 0) || pointers[number] == 0);
            const std::optional<size_t> block = this->file->FindNamed(isOwn ? replaced[number] : pointers[number]);
            found.push_back(block.has_value() ? this->materials.value(*block, -1) : -1);
        }
        return found;
    }

    [[nodiscard]] NModelPlace GetPlace(const NBlendItem& object) const
    {
        const QByteArray stored = "obmat"; // newer versions leave it out
        if(object.Contains(stored))
        {
            const NModelPlace found = ReadMatrix(object, stored);
            return found;
        }
        constexpr int MAX_LEVELS = 1000;
        NModelPlace place;
        const NBlendItem* current = &object;
        for(int level = 0; level < MAX_LEVELS && current != nullptr; level++)
        {
            const std::array<double, 3> move = ReadVector(*current, "loc", 0);
            const std::array<double, 3> addedMove = ReadVector(*current, "dloc", 0);
            const std::array<double, 3> size = ReadVector(*current, "size", 1);
            const std::array<double, 3> addedSize = ReadVector(*current, "dscale", 1);
            const NModelPlace turn = ReadTurn(*current, "d") * ReadTurn(*current, {});
            place = NModelPlace::Move(move[0] + addedMove[0], move[1] + addedMove[1], move[2] + addedMove[2]) * (turn * (NModelPlace::Scale(size[0] * addedSize[0], size[1] * addedSize[1], size[2] * addedSize[2]) * place));
            const NBlendItem* const parent = FindNamed(current->GetPointer("parent"));
            if(parent != nullptr)
            {
                place = GetBonePlace(*current, *parent) * (ReadMatrix(*current, "parentinv") * place);
            }
            current = parent;
        }
        return place;
    }

    // Objects can follow the end of a bone of the skeleton that they belong to.
    [[nodiscard]] NModelPlace GetBonePlace(const NBlendItem& object, const NBlendItem& parent) const
    {
        constexpr int BONE = 7;
        constexpr size_t MOVE = 12; // where the offset is in a matrix
        NModelPlace place;
        if(object.GetInteger("partype") == BONE)
        {
            const QByteArray name = object.GetText("parsubstr");
            const NBlendItem pose = this->file->Read(parent.GetPointer("pose"), parent);
            for(const NBlendItem& bone : this->file->ReadList(pose, "chanbase"))
            {
                if(bone.GetText("name") == name)
                {
                    place = ReadMatrix(bone, "pose_mat");
                    std::ranges::copy(ReadVector(bone, "pose_tail", 0), place.cells.begin() + MOVE);
                    break;
                }
            }
        }
        return place;
    }

    // Everything in the file that has a name
    [[nodiscard]] QByteArray MakeList() const
    {
        QByteArray text = "Blender " + QByteArray::number(this->file->GetVersion() / 100) + '.' + QByteArray::number(this->file->GetVersion() % 100) + "\r\n\r\n";
        for(const NBlendItem& item : this->items)
        {
            text += item.GetType() + ": " + GetName(item);
            if(item.GetType() == "Object")
            {
                const std::array<double, 3> place = GetPlace(item).MapPoint(0, 0, 0);
                text += " at " + QByteArray::number(place[0]) + ", " + QByteArray::number(place[1]) + ", " + QByteArray::number(place[2]);
                const NBlendItem* const data = FindNamed(item.GetPointer("data"));
                text += data != nullptr ? " with " + data->GetType() + ' ' + GetName(*data) : QByteArray();
                const NBlendItem* const parent = FindNamed(item.GetPointer("parent"));
                text += parent != nullptr ? " in " + GetName(*parent) : QByteArray();
            }
            text += "\r\n";
        }
        return text;
    }

    NBlendPtr file;
    std::vector<NBlendItem> items;
    QHash<size_t, size_t> numbers; // block -> item
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<size_t, QString> pictures;
    QHash<size_t, int> materials;
};

// Packed files, which Blender writes itself, and which look like any other packed file from outside
[[nodiscard]] bool IsPacked(NPackerKind kind)
{
    return kind == NPackerKind::GZIP || kind == NPackerKind::ZSTD;
}

}

QStringList NBlendFormat::GetSuffixes() const
{
    return { QStringLiteral("blend") };
}

bool NBlendFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, NStreamPacker::MAGIC_SIZE);
    const NPackerKind kind = NStreamPacker::Detect(head);
    bool isMatch = NBlendFile::IsMatch(head);
    if(!isMatch && IsPacked(kind))
    {
        constexpr size_t MAX_BLOCK_SIZE = 256 * 1024; // enough for the first block
        QByteArray start(NBlendFile::MAGIC_SIZE, '\0');
        try
        {
            const NSourcePtr source = NStreamPacker::Open(kind, std::make_unique<NMemorySource>(file.Peek(0, MAX_BLOCK_SIZE)));
            source->ReadExact(reinterpret_cast<quint8*>(start.data()), NBlendFile::MAGIC_SIZE);
            isMatch = NBlendFile::IsMatch(start);
        }
        catch(const NArchiveError&)
        {
            isMatch = false; // some other packed file
        }
    }
    return isMatch;
}

NArchiveReaderPtr NBlendFormat::Open(const NFileReaderPtr& file) const
{
    const NPackerKind kind = NStreamPacker::Detect(file->Peek(0, NStreamPacker::MAGIC_SIZE));
    NArchiveReaderPtr reader;
    if(!IsPacked(kind))
    {
        reader = NBlendReader(file).Read();
        return reader;
    }
    QByteArray data;
    try
    {
        const NSourcePtr source = NStreamPacker::Open(kind, std::make_unique<NFileSource>(file, 0, file->GetSize()));
        data = NGamePack::ReadAll(*source, NDocumentFiles::MAX_SIZE);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::TOO_LARGE)
        {
            throw;
        }
        // shortcut: such a file is only unpacked, until large data can be kept outside of the memory
        reader = NStreamFormat().Open(file);
        return reader;
    }
    reader = NBlendReader(NDocumentFiles::Wrap(file, data)).Read();
    return reader;
}

}
