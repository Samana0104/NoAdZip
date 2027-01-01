#include "NOpenGexFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NTokenReader.h"

namespace NoAdZip
{

namespace
{

constexpr NTokenReader::NRules RULES{ .marks = "{}()[]=", .comment = "//", .separators = ",", .hasLongComments = true };

// A structure of the Open Data Description Language: type $name (property = value) { ... }
struct NItem
{
    QByteArray type;
    QByteArray name;
    QHash<QByteArray, QByteArray> properties;
    std::vector<NItem> children;
    std::vector<double> numbers;   // the content of lists with numbers
    std::vector<QByteArray> texts; // and of the others, such as names of other structures

    [[nodiscard]] const NItem* Find(QByteArrayView wanted) const
    {
        const auto found = std::ranges::find_if(this->children, [wanted](const NItem& child)
                                                {
                                                    return child.type == wanted;
                                                });
        return found == this->children.end() ? nullptr : &*found;
    }
};

[[nodiscard]] bool IsList(const QByteArray& type)
{
    static const QSet<QByteArray> NAMES{ "bool", "int8", "int16", "int32", "int64", "unsigned_int8", "unsigned_int16", "unsigned_int32", "unsigned_int64", "half", "float", "double", "float16", "float32", "float64", "string", "ref", "type",
                                         "b", "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "h", "f", "d", "f16", "f32", "f64", "s", "r", "t" };
    const bool isList = NAMES.contains(type);
    return isList;
}

class NItemParser final
{
public:
    explicit NItemParser(QByteArray data)
        : tokens(std::move(data), RULES)
    {
    }

    [[nodiscard]] NItem Read()
    {
        NItem root;
        while(!this->tokens.IsAtEnd())
        {
            root.children.push_back(ReadItem(0));
        }
        return root;
    }

private:
    [[nodiscard]] NItem ReadItem(int depth)
    {
        constexpr int MAX_DEPTH = 200;
        NItem item;
        item.type = this->tokens.Read().toByteArray();
        const bool isList = IsList(item.type);
        QByteArrayView word = this->tokens.Read();
        while(word != "{")
        {
            if(word.isEmpty() || word == "}" || depth > MAX_DEPTH)
            {
                ThrowDamaged();
            }
            if(word == "[") // the size of the groups
            {
                this->tokens.SkipBlock('[', ']');
            }
            else if(word == "(")
            {
                ReadProperties(item);
            }
            else if(word.startsWith('$') || word.startsWith('%'))
            {
                item.name = word.toByteArray();
            }
            word = this->tokens.Read();
        }
        if(isList)
        {
            ReadList(item);
            return item;
        }
        while(this->tokens.Peek() != "}")
        {
            if(this->tokens.IsAtEnd())
            {
                ThrowDamaged();
            }
            item.children.push_back(ReadItem(depth + 1));
        }
        static_cast<void>(this->tokens.Read());
        return item;
    }

    void ReadProperties(NItem& item)
    {
        while(true)
        {
            const QByteArray key = this->tokens.Read().toByteArray();
            if(key.isEmpty())
            {
                ThrowDamaged();
            }
            if(key == ")")
            {
                break;
            }
            this->tokens.Expect("=");
            item.properties.insert(key, this->tokens.Read().toByteArray());
        }
    }

    // Groups in the list are not kept apart.
    void ReadList(NItem& item)
    {
        int depth = 1;
        while(depth > 0)
        {
            const QByteArrayView word = this->tokens.Read();
            const bool isText = this->tokens.IsText();
            if(word.isEmpty() && !isText)
            {
                ThrowDamaged();
            }
            if(!isText && (word == "{" || word == "}"))
            {
                depth += word == "{" ? 1 : -1;
                continue;
            }
            bool isNumber = false;
            const double number = isText ? 0 : ToNumber(word, isNumber);
            if(isNumber)
            {
                item.numbers.push_back(number);
            }
            else
            {
                item.texts.push_back(word.toByteArray());
            }
        }
    }

    // Numbers can be the bits of a float, such as 0x3F800000.
    [[nodiscard]] static double ToNumber(QByteArrayView word, bool& isNumber)
    {
        double number = word.toDouble(&isNumber);
        if(!isNumber && word.startsWith("0x"))
        {
            number = std::bit_cast<float>(word.sliced(2).toUInt(&isNumber, 16));
        }
        return number;
    }

    NTokenReader tokens;
};

template <size_t SIZE>
void AddGroups(const NItem& list, std::vector<std::array<float, SIZE>>& out)
{
    for(size_t start = 0; start + SIZE <= list.numbers.size(); start += SIZE)
    {
        std::array<float, SIZE> group{};
        std::ranges::transform(std::span(list.numbers).subspan(start, SIZE), group.begin(), [](double number)
                               {
                                   return static_cast<float>(number);
                               });
        out.push_back(group);
    }
}

class NOpenGexReader final
{
public:
    explicit NOpenGexReader(const NFileReaderPtr& file)
        : root(std::make_shared<const NItem>(NItemParser(NTokenReader::ToUtf8(NDocumentFiles::Read(*file))).Read()))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        for(const NItem& item : this->root->children)
        {
            if(item.type == "GeometryObject")
            {
                this->objects.insert(item.name, &item);
            }
            else if(item.type == "Material")
            {
                AddMaterial(item);
            }
        }
        for(const NItem& item : this->root->children)
        {
            AddNode(item, NModelPlace());
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    // The first text in the structure of this type
    [[nodiscard]] static QByteArray GetText(const NItem& parent, QByteArrayView type)
    {
        const NItem* const item = parent.Find(type);
        const bool hasText = item != nullptr && !item->children.empty() && !item->children.front().texts.empty();
        return hasText ? item->children.front().texts.front() : QByteArray();
    }

    void AddMaterial(const NItem& item)
    {
        NModelMaterial material;
        material.name = QString::fromUtf8(GetText(item, "Name"));
        for(const NItem& child : item.children)
        {
            if(child.properties.value("attrib") != "diffuse" || child.children.empty())
            {
                continue;
            }
            const NItem& value = child.children.front();
            if(child.type == "Color" && value.numbers.size() >= material.color.size())
            {
                std::copy_n(value.numbers.begin(), material.color.size(), material.color.begin());
            }
            else if(child.type == "Texture" && !value.texts.empty())
            {
                material.texture = QString::fromUtf8(value.texts.front());
            }
        }
        this->materials.insert(item.name, this->files.AddMaterial(std::move(material)));
    }

    [[nodiscard]] static NModelPlace ReadPlace(const NItem& node)
    {
        constexpr size_t AXES = 3;
        NModelPlace place;
        for(const NItem& step : node.children)
        {
            // Steps with the mark only count for the thing itself, which is close enough here.
            const std::vector<double> numbers = step.children.empty() ? std::vector<double>() : step.children.front().numbers;
            const QByteArray kind = step.properties.value("kind");
            const QByteArray axis = kind.isEmpty() ? QByteArray() : kind.right(1);
            const bool isAxis = kind.size() == 1 && axis >= "x" && axis <= "z";
            const size_t index = isAxis ? static_cast<size_t>(axis.front() - 'x') : 0;
            if(step.type == "Transform" && numbers.size() >= place.cells.size())
            {
                NModelPlace matrix;
                std::copy_n(numbers.begin(), matrix.cells.size(), matrix.cells.begin());
                place = place * matrix;
            }
            else if((step.type == "Translation" || step.type == "Scale") && !numbers.empty())
            {
                const bool isScale = step.type == "Scale";
                std::array<double, AXES> vector{};
                vector.fill(isScale ? 1 : 0);
                if(isAxis)
                {
                    vector[index] = numbers.front();
                }
                else if(numbers.size() >= AXES)
                {
                    std::copy_n(numbers.begin(), AXES, vector.begin());
                }
                place = place * (isScale ? NModelPlace::Scale(vector[0], vector[1], vector[2]) : NModelPlace::Move(vector[0], vector[1], vector[2]));
            }
            else if(step.type == "Rotation" && !numbers.empty())
            {
                if(kind == "quaternion" && numbers.size() > AXES)
                {
                    place = place * NModelPlace::Turn(numbers[0], numbers[1], numbers[2], numbers[3]);
                }
                else
                {
                    std::array<double, AXES> direction{};
                    const bool isFree = !isAxis && numbers.size() > AXES;
                    direction[index] = 1;
                    if(isFree)
                    {
                        std::copy_n(numbers.begin() + 1, AXES, direction.begin());
                    }
                    const double length = std::hypot(direction[0], direction[1], direction[2]);
                    const double scale = length > 0 ? std::sin(numbers.front() / 2) / length : 0;
                    place = place * NModelPlace::Turn(direction[0] * scale, direction[1] * scale, direction[2] * scale, std::cos(numbers.front() / 2));
                }
            }
        }
        return place;
    }

    void AddNode(const NItem& node, const NModelPlace& parent)
    {
        if(!node.type.endsWith("Node"))
        {
            return;
        }
        const NModelPlace place = parent * ReadPlace(node);
        const NItem* const object = this->objects.value(GetText(node, "ObjectRef"), nullptr);
        if(node.type == "GeometryNode" && object != nullptr)
        {
            std::vector<int> used;
            for(const NItem& child : node.children)
            {
                if(child.type == "MaterialRef" && !child.children.empty() && !child.children.front().texts.empty())
                {
                    const size_t index = child.properties.value("index").toUInt();
                    constexpr size_t MAX_MATERIALS = 1000;
                    used.resize(std::max(used.size(), std::min(index, MAX_MATERIALS) + 1), -1);
                    used[std::min(index, MAX_MATERIALS)] = this->materials.value(child.children.front().texts.front(), -1);
                }
            }
            this->files.AddMesh(QString::fromUtf8(GetText(node, "Name")), [all = this->root, object]
                                {
                                    NModelMeshPtr mesh = LoadMesh(*object);
                                    return mesh;
                                },
                                place, std::move(used));
        }
        for(const NItem& child : node.children)
        {
            AddNode(child, place);
        }
    }

    [[nodiscard]] static NModelMeshPtr LoadMesh(const NItem& object)
    {
        auto mesh = std::make_shared<NModelMesh>();
        for(const NItem& part : object.children)
        {
            // Others are for things that are far away.
            const bool isFinest = part.properties.value("lod", "0") == "0";
            if(part.type == "Mesh" && isFinest)
            {
                AddMesh(*mesh, part);
            }
        }
        return mesh;
    }

    static void AddMesh(NModelMesh& mesh, const NItem& part)
    {
        const quint32 first = static_cast<quint32>(mesh.points.size());
        for(const NItem& list : part.children)
        {
            const QByteArray meaning = list.properties.value("attrib");
            const bool hasNumbers = list.type == "VertexArray" && !list.children.empty() && list.properties.value("morph", "0") == "0";
            if(hasNumbers && meaning == "position")
            {
                AddGroups(list.children.front(), mesh.points);
            }
            else if(hasNumbers && meaning == "normal")
            {
                AddGroups(list.children.front(), mesh.normals);
            }
            else if(hasNumbers && (meaning == "texcoord" || meaning == "texcoord[0]"))
            {
                AddGroups(list.children.front(), mesh.coords);
            }
        }
        const quint32 count = static_cast<quint32>(mesh.points.size()) - first;
        const QByteArray kind = part.properties.value("primitive", "triangles");
        const bool isStrip = kind.endsWith("_strip");
        const size_t size = kind == "points" ? 1 : kind.startsWith("line") ? 2
                                               : kind == "quads"           ? 4
                                                                           : 3;
        const auto addFaces = [&](const std::vector<double>& indices, int material, bool isTurned)
        {
            for(size_t start = 0; start + size <= indices.size(); start += isStrip ? 1 : size)
            {
                std::array<size_t, 4> places{ start, start + 1, start + 2, start + 3 };
                if((isStrip && size == 3 && start % 2 != 0) != isTurned && size > 2)
                {
                    std::reverse(places.begin(), places.begin() + static_cast<ptrdiff_t>(size));
                }
                for(size_t corner = 0; corner < size; corner++)
                {
                    const double index = indices[places[corner]];
                    if(!(index >= 0 && index < count))
                    {
                        ThrowDamaged();
                    }
                    const quint32 point = first + static_cast<quint32>(index);
                    mesh.corners.push_back({ point, point, point });
                }
                mesh.EndFace(material);
            }
        };
        bool hasIndices = false;
        for(const NItem& list : part.children)
        {
            if(list.type == "IndexArray" && !list.children.empty())
            {
                hasIndices = true;
                constexpr int MAX_MATERIAL = 1000;
                addFaces(list.children.front().numbers, std::clamp(list.properties.value("material").toInt(), 0, MAX_MATERIAL), list.properties.value("front") == "cw");
            }
        }
        if(!hasIndices)
        {
            std::vector<double> indices(count);
            std::iota(indices.begin(), indices.end(), 0.0);
            addFaces(indices, 0, false);
        }
    }

    std::shared_ptr<const NItem> root;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<QByteArray, const NItem*> objects;
    QHash<QByteArray, int> materials;
};

}

QStringList NOpenGexFormat::GetSuffixes() const
{
    return { QStringLiteral("ogex") };
}

bool NOpenGexFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    if(!head.contains("Metric") && !head.contains("GeometryNode"))
    {
        return false;
    }
    NTokenReader tokens(NTokenReader::ToUtf8(head), RULES);
    const QByteArrayView first = tokens.Read();
    const QByteArrayView next = tokens.Read();
    const bool isMatch = (first == "Metric" && next == "(") || (first == "GeometryNode" && (next == "{" || next.startsWith('$')));
    return isMatch;
}

NArchiveReaderPtr NOpenGexFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NOpenGexReader(file).Read();
    return reader;
}

}
