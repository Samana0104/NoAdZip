#include "NUsdCrateWriter.h"

#include "NArchiveError.h"
#include "NLz4Encoder.h"
#include "NUsdCrate.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LIST_END = 0xFFFFFFFF;
constexpr size_t HEADER_SIZE = 88;
constexpr size_t ALIGNMENT = 8;

constexpr int TYPE_SHIFT = 48;
constexpr quint64 ARRAY_BIT = 1ULL << 63;
constexpr quint64 INLINE_BIT = 1ULL << 62;
constexpr quint64 PACKED_BIT = 1ULL << 61;

constexpr quint64 TYPE_BOOL = 1;
constexpr quint64 TYPE_INT = 3;
constexpr quint64 TYPE_FLOAT = 8;
constexpr quint64 TYPE_DOUBLE = 9;
constexpr quint64 TYPE_TEXT = 10;
constexpr quint64 TYPE_TOKEN = 11;
constexpr quint64 TYPE_FILE_PATH = 12;
constexpr quint64 TYPE_FLOAT2 = 20; // and 24 for three numbers
constexpr quint64 TYPES_PER_WIDTH = 4;
constexpr quint64 TYPE_TOKEN_CHANGES = 32;
constexpr quint64 TYPE_PATH_CHANGES = 34;
constexpr quint64 TYPE_TOKENS = 41;
constexpr quint64 TYPE_SPECIFIER = 42;
constexpr quint64 TYPE_VARIABILITY = 44;

constexpr quint32 KIND_ATTRIBUTE = 1;
constexpr quint32 KIND_NODE = 6;
constexpr quint32 KIND_ROOT = 7;
constexpr quint32 KIND_RELATION = 8;

[[nodiscard]] constexpr quint64 MakeInline(quint64 type, quint64 value)
{
    return INLINE_BIT | type << TYPE_SHIFT | value;
}

// One byte says that there is only one part, and then come the packed data.
[[nodiscard]] std::vector<quint8> Pack(const std::vector<quint8>& data)
{
    std::vector<quint8> packed = NLz4Encoder::PackBlock(data, NPackLevel::BEST);
    packed.insert(packed.begin(), quint8{ 0 });
    return packed;
}

// Stores the differences between neighbors, with two bits for the size of each one. The most common one needs no more.
[[nodiscard]] std::vector<quint8> PackNumbers(const std::vector<quint32>& numbers)
{
    constexpr size_t CODES = 4; // in one byte
    constexpr size_t CODE_BITS = 2;
    std::vector<quint32> steps(numbers.size());
    std::adjacent_difference(numbers.begin(), numbers.end(), steps.begin());
    std::map<quint32, size_t> counts;
    for(const quint32 step : steps)
    {
        counts[step]++;
    }
    const quint32 common = std::ranges::max_element(counts, {}, &std::pair<const quint32, size_t>::second)->first;
    std::vector<quint8> codes((numbers.size() + CODES - 1) / CODES);
    NByteBuilder values;
    for(size_t index = 0; index < steps.size(); index++)
    {
        const quint32 step = steps[index];
        const qint32 distance = static_cast<qint32>(step);
        quint8 code = 0;
        if(step == common)
        {
            continue;
        }
        if(distance == static_cast<qint8>(distance))
        {
            code = 1;
            values.AddU8(static_cast<quint8>(step));
        }
        else if(distance == static_cast<qint16>(distance))
        {
            code = 2;
            values.AddLe(static_cast<quint16>(step));
        }
        else
        {
            code = 3;
            values.AddLe(step);
        }
        codes[index / CODES] |= static_cast<quint8>(code << index % CODES * CODE_BITS);
    }
    NByteBuilder data;
    data.AddLe(common);
    data.AddBytes(codes);
    data.AddBytes(values.GetBytes());
    const std::vector<quint8> packed = Pack(data.GetBytes());
    return packed;
}

}

NUsdCrateWriter::NUsdCrateWriter()
{
    // Properties have negative numbers, so none of them can have the number 0.
    static_cast<void>(GetToken(QByteArrayLiteral(";-)")));
    this->file.AddBytes(QByteArray(HEADER_SIZE, '\0'));
}

quint32 NUsdCrateWriter::GetToken(const QByteArray& text)
{
    const auto known = this->tokenNumbers.constFind(text);
    if(known != this->tokenNumbers.cend())
    {
        return *known;
    }
    const quint32 number = static_cast<quint32>(this->tokens.size());
    this->tokens.push_back(text);
    this->tokenNumbers.insert(text, number);
    return number;
}

quint32 NUsdCrateWriter::GetString(const QByteArray& text)
{
    const auto known = this->stringNumbers.constFind(text);
    if(known != this->stringNumbers.cend())
    {
        return *known;
    }
    const quint32 number = static_cast<quint32>(this->strings.size());
    this->strings.push_back(GetToken(text));
    this->stringNumbers.insert(text, number);
    return number;
}

quint32 NUsdCrateWriter::AddPath(quint32 parent, const QByteArray& path, const QByteArray& name, bool isProperty)
{
    const quint32 number = static_cast<quint32>(this->paths.size());
    this->paths.push_back({ name, isProperty, {} });
    this->pathNumbers.insert(path, number);
    if(number != parent)
    {
        this->paths[parent].children.push_back(number);
    }
    static_cast<void>(GetToken(name));
    return number;
}

void NUsdCrateWriter::AddPaths(const NUsdNode& node, quint32 parent, const QByteArray& parentPath)
{
    const QByteArray path = parentPath + '/' + node.name;
    const quint32 number = AddPath(parent, path, node.name, false);
    for(const NUsdNode& child : node.children)
    {
        AddPaths(child, number, path);
    }
    for(const NUsdAttribute& attribute : node.attributes)
    {
        static_cast<void>(AddPath(number, path + '.' + attribute.name, attribute.name, true));
    }
}

quint64 NUsdCrateWriter::StartValue()
{
    this->file.Pad(ALIGNMENT);
    return this->file.GetBytes().size();
}

NUsdCrateWriter::NReference NUsdCrateWriter::AddNumbers(const std::vector<quint32>& numbers)
{
    constexpr size_t MIN_PACKED_COUNT = 16;
    const quint64 place = StartValue();
    this->file.AddLe(static_cast<quint64>(numbers.size()));
    if(numbers.size() >= MIN_PACKED_COUNT)
    {
        AddPacked(this->file, numbers);
        return ARRAY_BIT | PACKED_BIT | TYPE_INT << TYPE_SHIFT | place;
    }
    for(const quint32 number : numbers)
    {
        this->file.AddLe(number);
    }
    return ARRAY_BIT | TYPE_INT << TYPE_SHIFT | place;
}

NUsdCrateWriter::NReference NUsdCrateWriter::AddFractions(const std::vector<float>& numbers, size_t width)
{
    const quint64 type = width == 1 ? TYPE_FLOAT : TYPE_FLOAT2 + (width - 2) * TYPES_PER_WIDTH;
    const quint64 place = StartValue();
    this->file.AddLe(static_cast<quint64>(numbers.size() / width));
    this->file.AddFloats(numbers);
    return ARRAY_BIT | type << TYPE_SHIFT | place;
}

NUsdCrateWriter::NReference NUsdCrateWriter::AddTokens(const std::vector<QByteArray>& names)
{
    const quint64 place = StartValue();
    this->file.AddLe(static_cast<quint64>(names.size()));
    for(const QByteArray& name : names)
    {
        this->file.AddLe(GetToken(name));
    }
    return TYPE_TOKENS << TYPE_SHIFT | place;
}

NUsdCrateWriter::NReference NUsdCrateWriter::AddTarget(const QByteArray& path)
{
    constexpr quint8 IS_WHOLE_LIST = 0x01 | 0x02;
    const quint64 place = StartValue();
    this->file.AddU8(IS_WHOLE_LIST);
    this->file.AddLe(quint64{ 1 });
    this->file.AddLe(this->pathNumbers.value(path));
    return TYPE_PATH_CHANGES << TYPE_SHIFT | place;
}

NUsdCrateWriter::NReference NUsdCrateWriter::MakeValue(const NUsdAttribute& attribute)
{
    NReference reference = 0;
    if(const bool* isOn = std::get_if<bool>(&attribute.value))
    {
        reference = MakeInline(TYPE_BOOL, *isOn ? 1 : 0);
    }
    else if(const std::vector<quint32>* numbers = std::get_if<std::vector<quint32>>(&attribute.value))
    {
        reference = AddNumbers(*numbers);
    }
    else if(const std::vector<float>* fractions = std::get_if<std::vector<float>>(&attribute.value))
    {
        const size_t width = NUsdScene::GetWidth(attribute.type);
        if(attribute.IsArray())
        {
            reference = AddFractions(*fractions, width);
        }
        else if(width == 1)
        {
            reference = MakeInline(TYPE_FLOAT, std::bit_cast<quint32>(fractions->front()));
        }
        else
        {
            const quint64 place = StartValue();
            this->file.AddFloats(*fractions);
            reference = (TYPE_FLOAT2 + (width - 2) * TYPES_PER_WIDTH) << TYPE_SHIFT | place;
        }
    }
    else if(const QByteArray* text = std::get_if<QByteArray>(&attribute.value))
    {
        reference = attribute.type == "string" ? MakeInline(TYPE_TEXT, GetString(*text)) : MakeInline(attribute.type == "asset" ? TYPE_FILE_PATH : TYPE_TOKEN, GetToken(*text));
    }
    return reference;
}

void NUsdCrateWriter::AddSpec(const QByteArray& path, quint32 kind, const NFields& values)
{
    this->specs.push_back({ this->pathNumbers.value(path), static_cast<quint32>(this->fieldLists.size()), kind });
    for(const auto& [name, value] : values)
    {
        const std::pair field(GetToken(name), value);
        const auto [known, isNew] = this->fieldNumbers.emplace(field, static_cast<quint32>(this->fields.size()));
        if(isNew)
        {
            this->fields.push_back(field);
        }
        this->fieldLists.push_back(known->second);
    }
    this->fieldLists.push_back(LIST_END);
}

void NUsdCrateWriter::AddAttribute(const NUsdAttribute& attribute, const QByteArray& nodePath)
{
    NFields values;
    if(!attribute.IsRelation())
    {
        values.emplace_back("typeName", MakeInline(TYPE_TOKEN, GetToken(attribute.type)));
    }
    if(attribute.isUniform || attribute.IsRelation())
    {
        values.emplace_back("variability", MakeInline(TYPE_VARIABILITY, 1));
    }
    if(!attribute.interpolation.isEmpty())
    {
        values.emplace_back("interpolation", MakeInline(TYPE_TOKEN, GetToken(attribute.interpolation)));
    }
    if(!attribute.target.isEmpty())
    {
        values.emplace_back(attribute.IsRelation() ? "targetPaths" : "connectionPaths", AddTarget(attribute.target));
    }
    if(!std::holds_alternative<std::monostate>(attribute.value))
    {
        values.emplace_back("default", MakeValue(attribute));
    }
    AddSpec(nodePath + '.' + attribute.name, attribute.IsRelation() ? KIND_RELATION : KIND_ATTRIBUTE, values);
}

void NUsdCrateWriter::AddNode(const NUsdNode& node, const QByteArray& parentPath)
{
    constexpr quint8 GOES_IN_FRONT = 0x20;
    const QByteArray path = parentPath + '/' + node.name;
    NFields values{ { "specifier", MakeInline(TYPE_SPECIFIER, 0) }, { "typeName", MakeInline(TYPE_TOKEN, GetToken(node.type)) } };
    if(!node.displayName.isEmpty())
    {
        values.emplace_back("displayName", MakeInline(TYPE_TEXT, GetString(node.displayName.toUtf8())));
    }
    if(node.hasMaterial)
    {
        const quint64 place = StartValue();
        this->file.AddU8(GOES_IN_FRONT);
        this->file.AddLe(quint64{ 1 });
        this->file.AddLe(GetToken(NUsdScene::MATERIAL_SCHEMA.toByteArray()));
        values.emplace_back("apiSchemas", TYPE_TOKEN_CHANGES << TYPE_SHIFT | place);
    }
    std::vector<QByteArray> names;
    std::ranges::transform(node.attributes, std::back_inserter(names), &NUsdAttribute::name);
    if(!names.empty())
    {
        values.emplace_back("properties", AddTokens(names));
    }
    names.clear();
    std::ranges::transform(node.children, std::back_inserter(names), &NUsdNode::name);
    if(!names.empty())
    {
        values.emplace_back("primChildren", AddTokens(names));
    }
    AddSpec(path, KIND_NODE, values);
    for(const NUsdAttribute& attribute : node.attributes)
    {
        AddAttribute(attribute, path);
    }
    for(const NUsdNode& child : node.children)
    {
        AddNode(child, path);
    }
}

void NUsdCrateWriter::AddPacked(NByteBuilder& section, const std::vector<quint32>& numbers)
{
    const std::vector<quint8> packed = PackNumbers(numbers);
    section.AddLe(static_cast<quint64>(packed.size()));
    section.AddBytes(packed);
}

std::vector<quint8> NUsdCrateWriter::MakeTokens() const
{
    NByteBuilder names;
    for(const QByteArray& token : this->tokens)
    {
        names.AddBytes(token);
        names.AddU8(0);
    }
    const std::vector<quint8> packed = Pack(names.GetBytes());
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->tokens.size()));
    section.AddLe(static_cast<quint64>(names.GetBytes().size()));
    section.AddLe(static_cast<quint64>(packed.size()));
    section.AddBytes(packed);
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

std::vector<quint8> NUsdCrateWriter::MakeStrings() const
{
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->strings.size()));
    for(const quint32 token : this->strings)
    {
        section.AddLe(token);
    }
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

std::vector<quint8> NUsdCrateWriter::MakeFields() const
{
    std::vector<quint32> names;
    NByteBuilder values;
    for(const auto& [name, value] : this->fields)
    {
        names.push_back(name);
        values.AddLe(value);
    }
    const std::vector<quint8> packed = Pack(values.GetBytes());
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->fields.size()));
    AddPacked(section, names);
    section.AddLe(static_cast<quint64>(packed.size()));
    section.AddBytes(packed);
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

std::vector<quint8> NUsdCrateWriter::MakeFieldLists() const
{
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->fieldLists.size()));
    AddPacked(section, this->fieldLists);
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

std::vector<quint8> NUsdCrateWriter::MakePaths() const
{
    constexpr quint32 ONLY_NEIGHBOR = 0;
    constexpr quint32 ONLY_CHILD = 0U - 1;
    constexpr quint32 NOTHING = 0U - 2;
    struct NStep
    {
        quint32 path = 0;
        bool hasNeighbor = false;
    };
    std::vector<quint32> places;
    std::vector<quint32> names;
    std::vector<quint32> jumps;
    std::vector<quint32> waiting; // steps that have to know where their neighbor is
    std::vector<NStep> open{ { 0, false } };
    while(!open.empty())
    {
        const NStep step = open.back();
        open.pop_back();
        const NPath& path = this->paths[step.path];
        const quint32 number = static_cast<quint32>(places.size());
        const quint32 token = this->tokenNumbers.value(path.name);
        places.push_back(step.path);
        names.push_back(path.isProperty ? 0U - token : token);
        const bool hasChild = !path.children.empty();
        jumps.push_back(step.hasNeighbor ? ONLY_NEIGHBOR : hasChild ? ONLY_CHILD
                                                                    : NOTHING);
        for(size_t index = path.children.size(); index > 0; index--)
        {
            open.push_back({ path.children[index - 1], index < path.children.size() });
        }
        if(hasChild && step.hasNeighbor)
        {
            waiting.push_back(number);
        }
        else if(!hasChild && !step.hasNeighbor && !waiting.empty())
        {
            // The end of everything below the last step that has a neighbor
            jumps[waiting.back()] = number + 1 - waiting.back();
            waiting.pop_back();
        }
    }
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->paths.size()));
    section.AddLe(static_cast<quint64>(places.size()));
    AddPacked(section, places);
    AddPacked(section, names);
    AddPacked(section, jumps);
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

std::vector<quint8> NUsdCrateWriter::MakeSpecs() const
{
    NByteBuilder section;
    section.AddLe(static_cast<quint64>(this->specs.size()));
    for(const auto member : { &NSpec::path, &NSpec::fields, &NSpec::kind })
    {
        std::vector<quint32> numbers;
        std::ranges::transform(this->specs, std::back_inserter(numbers), member);
        AddPacked(section, numbers);
    }
    const std::vector<quint8> bytes = section.GetBytes();
    return bytes;
}

void NUsdCrateWriter::AddSections()
{
    constexpr qsizetype NAME_SIZE = 16;
    constexpr quint8 MINOR_VERSION = 8;
    constexpr size_t VERSION_SIZE = 8;
    const std::array<std::pair<const char*, std::vector<quint8>>, 6> sections{ {
        { "TOKENS", MakeTokens() },
        { "STRINGS", MakeStrings() },
        { "FIELDS", MakeFields() },
        { "FIELDSETS", MakeFieldLists() },
        { "PATHS", MakePaths() },
        { "SPECS", MakeSpecs() },
    } };
    NByteBuilder list;
    list.AddLe(static_cast<quint64>(sections.size()));
    for(const auto& [name, data] : sections)
    {
        list.AddBytes(QByteArray(name).leftJustified(NAME_SIZE, '\0'));
        list.AddLe(StartValue());
        list.AddLe(static_cast<quint64>(data.size()));
        this->file.AddBytes(data);
    }
    NByteBuilder header;
    header.AddBytes(NUsdCrate::MAGIC.toByteArray());
    header.AddU8(0);
    header.AddU8(MINOR_VERSION);
    header.Pad(VERSION_SIZE);
    header.AddLe(StartValue());
    this->file.AddBytes(list.GetBytes());
    this->file.SetBytes(0, header.GetBytes());
}

QByteArray NUsdCrateWriter::Write(const NUsdNode& scene)
{
    constexpr float METER = 1.0F;
    NUsdCrateWriter writer;
    const quint32 root = writer.AddPath(0, QByteArrayLiteral("/"), {}, false);
    writer.AddPaths(scene, root, {});
    const NFields values{
        { "defaultPrim", MakeInline(TYPE_TOKEN, writer.GetToken(scene.name)) },
        { "metersPerUnit", MakeInline(TYPE_DOUBLE, std::bit_cast<quint32>(METER)) },
        { "upAxis", MakeInline(TYPE_TOKEN, writer.GetToken(NUsdScene::UP_AXIS.toByteArray())) },
        { "primChildren", writer.AddTokens({ scene.name }) },
    };
    writer.AddSpec(QByteArrayLiteral("/"), KIND_ROOT, values);
    writer.AddNode(scene, {});
    writer.AddSections();
    return QByteArray(writer.file.GetBytes());
}

}
