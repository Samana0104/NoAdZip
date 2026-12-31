#include "NColladaFormat.h"

#include <QUrl>
#include <QXmlStreamReader>

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

struct NElement
{
    QString name;
    QXmlStreamAttributes attributes;
    QString text;
    std::vector<NElement> children;

    [[nodiscard]] const NElement* Find(QLatin1StringView child) const
    {
        const auto found = std::ranges::find(this->children, child, &NElement::name);
        return found == this->children.end() ? nullptr : &*found;
    }
    // The first element with this name anywhere below
    [[nodiscard]] const NElement* FindDeep(QLatin1StringView wanted) const
    {
        const NElement* found = Find(wanted);
        for(size_t index = 0; index < this->children.size() && found == nullptr; index++)
        {
            found = this->children[index].FindDeep(wanted);
        }
        return found;
    }
    [[nodiscard]] QString GetAttribute(QLatin1StringView attribute) const
    {
        const QString value = this->attributes.value(attribute).toString();
        return value;
    }
    [[nodiscard]] size_t GetNumber(QLatin1StringView attribute, size_t missing) const
    {
        bool isNumber = false;
        const size_t value = this->attributes.value(attribute).toUInt(&isNumber);
        return isNumber ? value : missing;
    }
};

[[nodiscard]] NElement ReadTree(const QByteArray& data)
{
    constexpr size_t MAX_DEPTH = 200;
    NElement root;
    std::vector<NElement*> open{ &root };
    QXmlStreamReader reader(data);
    while(!reader.atEnd())
    {
        switch(reader.readNext())
        {
        case QXmlStreamReader::StartElement:
        {
            if(open.size() > MAX_DEPTH)
            {
                ThrowDamaged();
            }
            NElement& added = open.back()->children.emplace_back();
            added.name = reader.name().toString();
            added.attributes = reader.attributes();
            open.push_back(&added); // stays valid, because its neighbors come after it is closed
            break;
        }
        case QXmlStreamReader::Characters:
            if(!reader.isWhitespace())
            {
                open.back()->text += reader.text();
            }
            break;
        case QXmlStreamReader::EndElement:
            open.pop_back();
            break;
        default:
            break;
        }
    }
    if(reader.hasError() && root.children.empty())
    {
        ThrowDamaged();
    }
    return root;
}

template <typename T>
[[nodiscard]] std::vector<T> ReadNumbers(const QString& text)
{
    std::vector<T> numbers;
    const QStringView view(text);
    qsizetype pos = 0;
    while(pos < view.size())
    {
        while(pos < view.size() && view[pos].isSpace())
        {
            pos++;
        }
        const qsizetype start = pos;
        while(pos < view.size() && !view[pos].isSpace())
        {
            pos++;
        }
        if(pos > start)
        {
            const QStringView word = view.sliced(start, pos - start);
            if constexpr(std::is_floating_point_v<T>)
            {
                bool isNumber = false;
                double number = word.toDouble(&isNumber);
                if(!isNumber) // some programs write 0,5
                {
                    number = word.toString().replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
                }
                numbers.push_back(static_cast<T>(number));
            }
            else
            {
                bool isNumber = false;
                const T number = word.toUInt(&isNumber);
                numbers.push_back(isNumber ? number : NModelMesh::NONE);
            }
        }
    }
    return numbers;
}

// The whole file, and its elements by their names
struct NScene
{
    NElement root;
    QHash<QString, const NElement*> elements;

    void Index(const NElement& element)
    {
        const QString id = element.GetAttribute(QLatin1StringView("id"));
        if(!id.isEmpty() && !this->elements.contains(id))
        {
            this->elements.insert(id, &element);
        }
        for(const NElement& child : element.children)
        {
            Index(child);
        }
    }
    // address: "#name"
    [[nodiscard]] const NElement* Follow(const QString& address) const
    {
        const NElement* const element = this->elements.value(QUrl::fromPercentEncoding(address.mid(address.indexOf(QLatin1Char('#')) + 1).toUtf8()), nullptr);
        return element;
    }
};

using NScenePtr = std::shared_ptr<const NScene>;

struct NInput
{
    QString meaning;
    const NElement* source = nullptr;
    size_t place = 0; // in the numbers of a corner
};

[[nodiscard]] std::vector<NInput> ReadInputs(const NScene& scene, const NElement& parent)
{
    std::vector<NInput> inputs;
    for(const NElement& child : parent.children)
    {
        if(child.name == QLatin1StringView("input"))
        {
            NInput input;
            input.meaning = child.GetAttribute(QLatin1StringView("semantic"));
            input.source = scene.Follow(child.GetAttribute(QLatin1StringView("source")));
            input.place = child.GetNumber(QLatin1StringView("offset"), 0);
            inputs.push_back(std::move(input));
        }
    }
    return inputs;
}

template <size_t SIZE>
[[nodiscard]] std::vector<std::array<float, SIZE>> ReadSource(const NScene& scene, const NElement* source)
{
    std::vector<std::array<float, SIZE>> values;
    const NElement* const accessor = source == nullptr ? nullptr : source->FindDeep(QLatin1StringView("accessor"));
    if(accessor == nullptr)
    {
        return values;
    }
    const NElement* list = scene.Follow(accessor->GetAttribute(QLatin1StringView("source")));
    list = list == nullptr ? source->Find(QLatin1StringView("float_array")) : list;
    if(list == nullptr)
    {
        return values;
    }
    const std::vector<float> numbers = ReadNumbers<float>(list->text);
    const size_t stride = std::max<size_t>(accessor->GetNumber(QLatin1StringView("stride"), 1), 1);
    const size_t count = accessor->GetNumber(QLatin1StringView("count"), 0);
    size_t pos = accessor->GetNumber(QLatin1StringView("offset"), 0);
    for(size_t index = 0; index < count && pos < numbers.size(); index++)
    {
        std::array<float, SIZE> value{};
        for(size_t part = 0; part < std::min(SIZE, stride) && pos + part < numbers.size(); part++)
        {
            value[part] = numbers[pos + part];
        }
        values.push_back(value);
        pos += stride;
    }
    return values;
}

// The lists of faces of a mesh. Each one has its own material.
[[nodiscard]] std::vector<const NElement*> FindFaces(const NElement& mesh)
{
    static const QStringList NAMES = QStringLiteral("triangles polylist polygons tristrips trifans lines linestrips").split(QLatin1Char(' '));
    std::vector<const NElement*> lists;
    for(const NElement& child : mesh.children)
    {
        if(NAMES.contains(child.name))
        {
            lists.push_back(&child);
        }
    }
    return lists;
}

class NMeshBuilder final
{
public:
    NMeshBuilder(const NScene& scene, const NElement& mesh)
        : scene(scene)
        , mesh(mesh)
    {
    }

    [[nodiscard]] NModelMeshPtr Build()
    {
        const std::vector<const NElement*> lists = FindFaces(this->mesh);
        for(size_t number = 0; number < lists.size(); number++)
        {
            AddFaces(*lists[number], static_cast<int>(number));
        }
        const NElement* const points = this->mesh.Find(QLatin1StringView("vertices"));
        if(lists.empty() && points != nullptr)
        {
            for(const NInput& input : ReadInputs(this->scene, *points))
            {
                if(input.meaning == QLatin1StringView("POSITION"))
                {
                    this->result->points = ReadSource<3>(this->scene, input.source);
                }
            }
        }
        return std::move(this->result);
    }

private:
    // Several lists of faces can use the same values.
    template <size_t SIZE>
    [[nodiscard]] quint32 GetStart(const NElement* source, std::vector<std::array<float, SIZE>>& all)
    {
        const auto known = this->starts.constFind(source);
        quint32 start = 0;
        if(known != this->starts.cend())
        {
            start = *known;
        }
        else
        {
            const std::vector<std::array<float, SIZE>> values = ReadSource<SIZE>(this->scene, source);
            start = static_cast<quint32>(all.size());
            all.insert(all.end(), values.begin(), values.end());
            this->starts.insert(source, start);
        }
        return start;
    }

    void AddFaces(const NElement& list, int material)
    {
        this->corners.clear();
        std::vector<NInput> inputs;
        this->stride = 1;
        for(const NInput& input : ReadInputs(this->scene, list))
        {
            this->stride = std::max(this->stride, input.place + 1);
            // A mesh has only one of these, however its address is written.
            const NElement* const shared = this->mesh.Find(QLatin1StringView("vertices"));
            if(input.meaning == QLatin1StringView("VERTEX") && shared != nullptr)
            {
                for(NInput inner : ReadInputs(this->scene, *shared))
                {
                    inner.place = input.place;
                    inputs.push_back(std::move(inner));
                }
            }
            else
            {
                inputs.push_back(input);
            }
        }
        std::optional<size_t> pointPlace;
        std::optional<size_t> coordPlace;
        std::optional<size_t> normalPlace;
        quint32 pointStart = 0;
        quint32 coordStart = 0;
        quint32 normalStart = 0;
        for(const NInput& input : inputs)
        {
            if(input.meaning == QLatin1StringView("POSITION") && !pointPlace.has_value())
            {
                pointPlace = input.place;
                pointStart = GetStart(input.source, this->result->points);
            }
            else if(input.meaning == QLatin1StringView("TEXCOORD") && !coordPlace.has_value())
            {
                coordPlace = input.place;
                coordStart = GetStart(input.source, this->result->coords);
            }
            else if(input.meaning == QLatin1StringView("NORMAL") && !normalPlace.has_value())
            {
                normalPlace = input.place;
                normalStart = GetStart(input.source, this->result->normals);
            }
        }
        if(!pointPlace.has_value())
        {
            return;
        }
        const auto readCorners = [&](const QString& text)
        {
            const std::vector<quint32> numbers = ReadNumbers<quint32>(text);
            const auto getNumber = [&](size_t corner, const std::optional<size_t>& place, quint32 start)
            {
                const quint32 number = place.has_value() ? numbers[corner * this->stride + *place] : NModelMesh::NONE;
                return number < NModelMesh::NONE - start ? number + start : NModelMesh::NONE;
            };
            this->corners.clear();
            for(size_t corner = 0; (corner + 1) * this->stride <= numbers.size(); corner++)
            {
                this->corners.push_back({ getNumber(corner, pointPlace, pointStart), getNumber(corner, coordPlace, coordStart), getNumber(corner, normalPlace, normalStart) });
            }
        };

        const NElement* const counts = list.Find(QLatin1StringView("vcount"));
        const std::vector<quint32> sizes = counts == nullptr ? std::vector<quint32>() : ReadNumbers<quint32>(counts->text);
        for(const NElement& child : list.children)
        {
            const bool hasHoles = child.name == QLatin1StringView("ph");
            const NElement* const outline = hasHoles ? child.Find(QLatin1StringView("p")) : &child;
            if(outline == nullptr || outline->name != QLatin1StringView("p"))
            {
                continue;
            }
            readCorners(outline->text);
            if(list.name == QLatin1StringView("polylist"))
            {
                size_t start = 0;
                for(const quint32 size : sizes)
                {
                    if(size > this->corners.size() - start)
                    {
                        break;
                    }
                    AddFace(start, size, material);
                    start += size;
                }
            }
            else if(list.name == QLatin1StringView("polygons") || list.name == QLatin1StringView("linestrips"))
            {
                AddFace(0, this->corners.size(), material);
            }
            else if(list.name == QLatin1StringView("tristrips") || list.name == QLatin1StringView("trifans"))
            {
                const bool isFan = list.name == QLatin1StringView("trifans");
                for(size_t last = 2; last < this->corners.size(); last++)
                {
                    const bool isOdd = !isFan && last % 2 != 0;
                    this->result->corners.push_back(this->corners[isFan ? 0 : last - (isOdd ? 1 : 2)]);
                    this->result->corners.push_back(this->corners[isOdd ? last - 2 : last - 1]);
                    this->result->corners.push_back(this->corners[last]);
                    this->result->EndFace(material);
                }
            }
            else
            {
                const size_t size = list.name == QLatin1StringView("lines") ? 2 : 3;
                for(size_t start = 0; start + size <= this->corners.size(); start += size)
                {
                    AddFace(start, size, material);
                }
            }
        }
    }

    void AddFace(size_t start, size_t size, int material)
    {
        const auto first = this->corners.begin() + static_cast<ptrdiff_t>(start);
        this->result->corners.insert(this->result->corners.end(), first, first + static_cast<ptrdiff_t>(size));
        this->result->EndFace(material);
    }

    const NScene& scene;
    const NElement& mesh;
    std::shared_ptr<NModelMesh> result = std::make_shared<NModelMesh>();
    QHash<const NElement*, quint32> starts;
    std::vector<NModelMesh::NCorner> corners; // of the list that is read now
    size_t stride = 1;
};

[[nodiscard]] NModelPlace ReadMatrix(const NElement& element)
{
    const std::vector<double> numbers = ReadNumbers<double>(element.text);
    NModelPlace place;
    if(numbers.size() >= place.cells.size())
    {
        std::copy_n(numbers.begin(), place.cells.size(), place.cells.begin());
        place = place.Transpose();
    }
    return place;
}

// The place of a node compared to its parent: all of its steps, one after another
[[nodiscard]] NModelPlace ReadPlace(const NElement& node)
{
    NModelPlace place;
    for(const NElement& step : node.children)
    {
        if(step.name == QLatin1StringView("matrix"))
        {
            place = place * ReadMatrix(step);
            continue;
        }
        const bool isStep = step.name == QLatin1StringView("translate") || step.name == QLatin1StringView("scale") || step.name == QLatin1StringView("rotate");
        const std::vector<double> numbers = isStep ? ReadNumbers<double>(step.text) : std::vector<double>();
        if(step.name == QLatin1StringView("translate") && numbers.size() >= 3)
        {
            place = place * NModelPlace::Move(numbers[0], numbers[1], numbers[2]);
        }
        else if(step.name == QLatin1StringView("scale") && numbers.size() >= 3)
        {
            place = place * NModelPlace::Scale(numbers[0], numbers[1], numbers[2]);
        }
        else if(step.name == QLatin1StringView("rotate") && numbers.size() >= 4)
        {
            const double half = numbers[3] * std::numbers::pi / 360;
            const double length = std::hypot(numbers[0], numbers[1], numbers[2]);
            const double scale = length > 0 ? std::sin(half) / length : 0;
            place = place * NModelPlace::Turn(numbers[0] * scale, numbers[1] * scale, numbers[2] * scale, std::cos(half));
        }
    }
    return place;
}

class NColladaReader final
{
public:
    NColladaReader(NPackedReader& reader, const NFileReaderPtr& file)
        : file(file)
        , files(reader)
    {
        const auto tree = std::make_shared<NScene>();
        tree->root = ReadTree(NDocumentFiles::Read(*file));
        tree->Index(tree->root);
        this->scene = tree;
    }

    void Read()
    {
        const NElement& root = this->scene->root.children.front();
        for(const NElement& library : root.children)
        {
            for(const NElement& item : library.children)
            {
                if(library.name == QLatin1StringView("library_images"))
                {
                    AddImage(item);
                }
            }
        }
        for(const NElement& library : root.children)
        {
            for(const NElement& item : library.children)
            {
                if(library.name == QLatin1StringView("library_materials"))
                {
                    AddMaterial(item);
                }
            }
        }
        const NElement* const choice = root.Find(QLatin1StringView("scene"));
        const NElement* const chosen = choice == nullptr ? nullptr : choice->Find(QLatin1StringView("instance_visual_scene"));
        const NElement* const visual = chosen == nullptr ? root.FindDeep(QLatin1StringView("visual_scene")) : this->scene->Follow(chosen->GetAttribute(QLatin1StringView("url")));
        if(visual != nullptr)
        {
            AddNodes(*visual, {}, 0);
        }
        // Shapes that the scene does not show
        for(const NElement& library : root.children)
        {
            for(const NElement& item : library.children)
            {
                if(library.name == QLatin1StringView("library_geometries") && !this->used.contains(&item))
                {
                    AddMesh(item, {}, nullptr);
                }
            }
        }
        this->files.Finish();
    }

private:
    void AddImage(const NElement& image)
    {
        const NElement* const data = image.FindDeep(QLatin1StringView("hex")) != nullptr ? image.FindDeep(QLatin1StringView("hex")) : image.Find(QLatin1StringView("data"));
        const NElement* const from = image.FindDeep(QLatin1StringView("init_from"));
        const NElement* const address = from == nullptr ? nullptr : from->Find(QLatin1StringView("ref")) != nullptr ? from->Find(QLatin1StringView("ref"))
                                                                                                                    : from;
        QString name;
        if(address != nullptr)
        {
            name = QUrl::fromPercentEncoding(address->text.trimmed().toUtf8()).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
        }
        if(data != nullptr)
        {
            name = this->files.AddTexture(name, this->file, QByteArray::fromHex(data->text.toLatin1()));
        }
        this->pictures.insert(image.GetAttribute(QLatin1StringView("id")), name);
    }

    // A texture names a sampler, which names a surface, which names an image. Some files leave out steps.
    [[nodiscard]] QString FindPicture(const NElement& effect, QString name) const
    {
        constexpr int MAX_STEPS = 4;
        QHash<QString, QString> next; // parameter -> what it names
        const NElement* const profile = effect.Find(QLatin1StringView("profile_COMMON"));
        for(const NElement* const parent : { &effect, profile, profile == nullptr ? nullptr : profile->Find(QLatin1StringView("technique")) })
        {
            for(size_t index = 0; parent != nullptr && index < parent->children.size(); index++)
            {
                const NElement& child = parent->children[index];
                if(child.name == QLatin1StringView("newparam"))
                {
                    const NElement* const source = child.FindDeep(QLatin1StringView("source"));
                    const NElement* const from = child.FindDeep(QLatin1StringView("init_from"));
                    const NElement* const instance = child.FindDeep(QLatin1StringView("instance_image"));
                    next[child.GetAttribute(QLatin1StringView("sid"))] = source != nullptr ? source->text.trimmed() : from != nullptr   ? from->text.trimmed()
                                                                                                                  : instance != nullptr ? instance->GetAttribute(QLatin1StringView("url")).mid(1)
                                                                                                                                        : QString();
                }
            }
        }
        for(int step = 0; step < MAX_STEPS && !this->pictures.contains(name); step++)
        {
            name = next.value(name);
        }
        const QString picture = this->pictures.value(name);
        return picture;
    }

    void AddMaterial(const NElement& item)
    {
        NModelMaterial material;
        const QString id = item.GetAttribute(QLatin1StringView("id"));
        material.name = item.GetAttribute(QLatin1StringView("name"));
        material.name = material.name.isEmpty() ? id : material.name;
        const NElement* const instance = item.Find(QLatin1StringView("instance_effect"));
        const NElement* const effect = instance == nullptr ? nullptr : this->scene->Follow(instance->GetAttribute(QLatin1StringView("url")));
        const NElement* const color = effect == nullptr ? nullptr : effect->FindDeep(QLatin1StringView("diffuse"));
        if(color != nullptr)
        {
            const NElement* const value = color->Find(QLatin1StringView("color"));
            const std::vector<double> numbers = value == nullptr ? std::vector<double>() : ReadNumbers<double>(value->text);
            if(numbers.size() >= material.color.size())
            {
                std::copy_n(numbers.begin(), material.color.size(), material.color.begin());
            }
            const NElement* const texture = color->Find(QLatin1StringView("texture"));
            if(texture != nullptr)
            {
                material.texture = FindPicture(*effect, texture->GetAttribute(QLatin1StringView("texture")));
            }
        }
        this->materials.insert(id, this->files.AddMaterial(std::move(material)));
    }

    void AddNodes(const NElement& parent, const NModelPlace& place, int depth)
    {
        constexpr int MAX_DEPTH = 200;
        constexpr quint32 MAX_NODES = 1'000'000;
        this->nodeCount++;
        // A damaged file can put a node into itself.
        if(depth > MAX_DEPTH || this->nodeCount > MAX_NODES)
        {
            ThrowDamaged();
        }
        for(const NElement& child : parent.children)
        {
            const NElement* const target = child.name.startsWith(QLatin1StringView("instance_")) ? this->scene->Follow(child.GetAttribute(QLatin1StringView("url"))) : nullptr;
            if(child.name == QLatin1StringView("node"))
            {
                AddNodes(child, place * ReadPlace(child), depth + 1);
            }
            else if(target != nullptr && child.name == QLatin1StringView("instance_node"))
            {
                AddNodes(*target, place * ReadPlace(*target), depth + 1);
            }
            else if(target != nullptr && child.name == QLatin1StringView("instance_geometry"))
            {
                AddMesh(*target, place, &child);
            }
            else if(target != nullptr && child.name == QLatin1StringView("instance_controller"))
            {
                AddSkin(*target, place, child);
            }
        }
    }

    // A mesh that hangs on a skeleton. The skeleton gives the place, and not the node.
    void AddSkin(const NElement& controller, const NModelPlace& place, const NElement& instance)
    {
        const NElement* current = &controller;
        NModelPlace inner = place;
        constexpr int MAX_STEPS = 10; // a morph can be between the skin and the shape
        for(int step = 0; step < MAX_STEPS && current != nullptr && current->name == QLatin1StringView("controller"); step++)
        {
            const NElement* const skin = current->Find(QLatin1StringView("skin"));
            const NElement* const morph = current->Find(QLatin1StringView("morph"));
            const NElement* const matrix = skin == nullptr ? nullptr : skin->Find(QLatin1StringView("bind_shape_matrix"));
            if(skin != nullptr)
            {
                inner = matrix == nullptr ? NModelPlace() : ReadMatrix(*matrix);
            }
            const NElement* const part = skin != nullptr ? skin : morph;
            current = part == nullptr ? nullptr : this->scene->Follow(part->GetAttribute(QLatin1StringView("source")));
        }
        if(current != nullptr)
        {
            AddMesh(*current, inner, &instance);
        }
    }

    void AddMesh(const NElement& geometry, const NModelPlace& place, const NElement* instance)
    {
        this->used.insert(&geometry);
        const NElement* mesh = geometry.Find(QLatin1StringView("mesh"));
        mesh = mesh == nullptr ? geometry.Find(QLatin1StringView("convex_mesh")) : mesh;
        if(mesh == nullptr)
        {
            return;
        }
        // The scene says what the names of materials in the mesh mean.
        QHash<QString, QString> meanings;
        const NElement* const common = instance == nullptr ? nullptr : instance->FindDeep(QLatin1StringView("technique_common"));
        for(size_t index = 0; common != nullptr && index < common->children.size(); index++)
        {
            const NElement& child = common->children[index];
            meanings.insert(child.GetAttribute(QLatin1StringView("symbol")), child.GetAttribute(QLatin1StringView("target")).mid(1));
        }
        std::vector<int> faces;
        for(const NElement* const list : FindFaces(*mesh))
        {
            const QString name = list->GetAttribute(QLatin1StringView("material"));
            faces.push_back(this->materials.value(meanings.value(name, name), -1));
        }
        const QString name = geometry.GetAttribute(QLatin1StringView("name"));
        this->files.AddMesh(name.isEmpty() ? geometry.GetAttribute(QLatin1StringView("id")) : name, [scene = this->scene, mesh]
                            {
                                NModelMeshPtr made = NMeshBuilder(*scene, *mesh).Build();
                                return made;
                            },
                            place, std::move(faces));
    }

    NFileReaderPtr file;
    NModelFiles files;
    NScenePtr scene;
    QHash<QString, QString> pictures;
    QHash<QString, int> materials;
    QSet<const NElement*> used;
    quint32 nodeCount = 0;
};

}

QStringList NColladaFormat::GetSuffixes() const
{
    return { QStringLiteral("dae") };
}

bool NColladaFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    const QByteArray head = file.Peek(0, HEAD_SIZE).replace('\0', QByteArray()); // also UTF-16
    const bool isMatch = head.contains("<COLLADA");
    return isMatch;
}

NArchiveReaderPtr NColladaFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    Append(*reader, file);
    return reader;
}

void NColladaFormat::Append(NPackedReader& reader, const NFileReaderPtr& file)
{
    NColladaReader(reader, file).Read();
}

}
