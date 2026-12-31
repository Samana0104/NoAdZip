#include "NSceneNode.h"

#include "NArchiveError.h"
#include "NTokenReader.h"
#include "NXmlElement.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 200;
constexpr NTokenReader::NRules RULES{ .marks = "{}[]", .comment = "#", .separators = "," };
constexpr NTokenReader::NRules LIST_RULES{ .marks = "", .comment = "#", .separators = "," };

using NNames = QHash<QByteArray, NSceneNodePtr>;

class NSceneParser final
{
public:
    explicit NSceneParser(const QByteArray& text)
        : reader(text, RULES)
    {
    }

    [[nodiscard]] NSceneNodePtr Read()
    {
        const auto root = std::make_shared<NSceneNode>();
        root->type = "Group";
        while(!this->reader.IsAtEnd())
        {
            AddStatement(*root, 0);
        }
        return root;
    }

private:
    // A thing, or one of the lines that only matter for a running scene
    void AddStatement(NSceneNode& parent, int depth)
    {
        const QByteArrayView word = this->reader.Read();
        if(word == "PROTO" || word == "EXTERNPROTO")
        {
            const bool isExternal = word != "PROTO";
            static_cast<void>(this->reader.Read()); // the name
            this->reader.Expect("[");
            this->reader.SkipBlock('[', ']');
            const QByteArrayView open = this->reader.Read(); // the content, or the addresses of the file
            if(!isExternal || open == "[")
            {
                this->reader.SkipBlock(isExternal ? '[' : '{', isExternal ? ']' : '}');
            }
        }
        else if(word == "ROUTE")
        {
            static_cast<void>(this->reader.Read());
            this->reader.Expect("TO");
            static_cast<void>(this->reader.Read());
        }
        else if(word == "PROFILE" || word == "COMPONENT" || word == "META" || word == "UNIT" || word == "IMPORT" || word == "EXPORT")
        {
            static_cast<void>(this->reader.ReadLine());
        }
        else if(!word.isEmpty())
        {
            const NSceneNodePtr child = ReadNode(word, depth);
            if(child != nullptr)
            {
                parent.children.push_back(child);
            }
        }
    }

    // first: its type, or DEF or USE. Returns nullptr for the ones that are missing.
    [[nodiscard]] NSceneNodePtr ReadNode(QByteArrayView first, int depth)
    {
        if(first == "NULL")
        {
            return nullptr;
        }
        if(first == "USE")
        {
            const NSceneNodePtr known = this->names.value(this->reader.Read().toByteArray());
            return known;
        }
        const auto node = std::make_shared<NSceneNode>();
        if(first == "DEF")
        {
            node->name = this->reader.Read().toByteArray();
            first = this->reader.Read();
        }
        node->type = first.toByteArray();
        this->reader.Expect("{");
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        while(true)
        {
            const QByteArrayView field = this->reader.Read();
            if(field == "}")
            {
                break;
            }
            if(field.isEmpty())
            {
                ThrowDamaged();
            }
            if(field == "ROUTE")
            {
                static_cast<void>(this->reader.Read());
                this->reader.Expect("TO");
                static_cast<void>(this->reader.Read());
                continue;
            }
            ReadField(*node, field.toByteArray(), depth);
        }
        if(!node->name.isEmpty())
        {
            this->names.insert(node->name, node);
        }
        return node;
    }

    // True for the words that can be the value of a field, which are not the name of the next field
    [[nodiscard]] static bool IsValue(QByteArrayView word)
    {
        const char first = word.isEmpty() ? '}' : word.front();
        return (first >= '0' && first <= '9') || first == '-' || first == '+' || first == '.' || word == "TRUE" || word == "FALSE" || word == "true" || word == "false";
    }

    void ReadField(NSceneNode& node, const QByteArray& field, int depth)
    {
        const QByteArrayView next = this->reader.Peek();
        if(next == "[")
        {
            static_cast<void>(this->reader.Read());
            ReadList(node, field, depth);
            return;
        }
        const qsizetype start = this->reader.GetPos();
        qsizetype end = start;
        while(!this->reader.IsAtEnd())
        {
            const qsizetype before = this->reader.GetPos();
            const QByteArrayView word = this->reader.Read();
            if(!this->reader.IsText() && !IsValue(word))
            {
                const bool isFirst = end == start;
                const bool isNode = word == "DEF" || word == "USE" || word == "NULL" || this->reader.Peek() == "{";
                if(isFirst && isNode && word != "}")
                {
                    const NSceneNodePtr child = ReadNode(word, depth + 1);
                    if(child != nullptr)
                    {
                        node.children.push_back(child);
                    }
                }
                else
                {
                    this->reader.Rewind(before);
                }
                break;
            }
            end = this->reader.GetPos();
        }
        if(end > start)
        {
            node.fields.insert(field, this->reader.GetPart(start, end).toByteArray());
        }
    }

    // Numbers, texts, or things
    void ReadList(NSceneNode& node, const QByteArray& field, int depth)
    {
        const qsizetype start = this->reader.GetPos();
        qsizetype end = start;
        while(true)
        {
            const qsizetype before = this->reader.GetPos();
            const QByteArrayView word = this->reader.Read();
            if(word.isEmpty() && !this->reader.IsText())
            {
                ThrowDamaged();
            }
            if(word == "]" && !this->reader.IsText())
            {
                break;
            }
            if(!this->reader.IsText() && !IsValue(word))
            {
                this->reader.Rewind(before);
                AddStatement(node, depth + 1);
                continue;
            }
            end = this->reader.GetPos();
        }
        if(end > start)
        {
            node.fields.insert(field, this->reader.GetPart(start, end).toByteArray());
        }
    }

    NTokenReader reader;
    NNames names;
};

[[nodiscard]] NSceneNodePtr ConvertXml(const NXmlElement& element, NNames& names)
{
    const QByteArray used = element.GetAttribute(QLatin1StringView("USE")).toUtf8();
    if(!used.isEmpty())
    {
        const NSceneNodePtr known = names.value(used);
        return known;
    }
    const auto node = std::make_shared<NSceneNode>();
    node->type = element.name.toUtf8();
    node->name = element.GetAttribute(QLatin1StringView("DEF")).toUtf8();
    for(const QXmlStreamAttribute& attribute : element.attributes)
    {
        node->fields.insert(attribute.name().toUtf8(), attribute.value().toUtf8());
    }
    for(const NXmlElement& child : element.children)
    {
        const bool isProto = child.name == QLatin1StringView("ProtoDeclare") || child.name == QLatin1StringView("ExternProtoDeclare");
        const NSceneNodePtr converted = isProto ? nullptr : ConvertXml(child, names);
        if(converted != nullptr)
        {
            node->children.push_back(converted);
        }
    }
    if(!node->name.isEmpty())
    {
        names.insert(node->name, node);
    }
    return node;
}

}

NSceneNodePtr NSceneNode::ReadText(const QByteArray& text)
{
    const NSceneNodePtr root = NSceneParser(text).Read();
    return root;
}

NSceneNodePtr NSceneNode::ReadXml(const QByteArray& xml)
{
    const NXmlElement tree = NXmlElement::ReadTree(xml);
    const NXmlElement* const scene = tree.FindDeep(QLatin1StringView("Scene"));
    if(scene == nullptr)
    {
        ThrowDamaged();
    }
    NNames names;
    const NSceneNodePtr root = ConvertXml(*scene, names);
    return root;
}

const NSceneNode* NSceneNode::Find(std::initializer_list<QByteArrayView> types) const
{
    const auto found = std::ranges::find_if(this->children, [types](const NSceneNodePtr& child)
                                            {
                                                return std::ranges::find(types, QByteArrayView(child->type)) != types.end();
                                            });
    return found == this->children.end() ? nullptr : found->get();
}

std::vector<double> NSceneNode::GetNumbers(const QByteArray& field) const
{
    std::vector<double> numbers;
    const auto found = this->fields.constFind(field);
    if(found != this->fields.cend())
    {
        NTokenReader reader(*found, LIST_RULES);
        while(!reader.IsAtEnd())
        {
            numbers.push_back(reader.ReadNumber());
        }
    }
    return numbers;
}

double NSceneNode::GetNumber(const QByteArray& field, double missing) const
{
    const std::vector<double> numbers = GetNumbers(field);
    return numbers.empty() ? missing : numbers.front();
}

bool NSceneNode::GetSwitch(const QByteArray& field, bool missing) const
{
    const QByteArray value = this->fields.value(field).trimmed().toLower();
    return value.isEmpty() ? missing : value == "true";
}

QString NSceneNode::GetFirstText(const QByteArray& field) const
{
    const QByteArray value = this->fields.value(field).trimmed();
    QByteArray text = value;
    if(value.startsWith('"'))
    {
        text = NTokenReader(value, LIST_RULES).Read().toByteArray();
    }
    return QString::fromUtf8(text);
}

}
