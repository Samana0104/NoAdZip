#include "NFbxTree.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NFileSource.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "Kaydara FBX Binary  " };
constexpr int MAX_DEPTH = 64;
constexpr size_t MAX_VALUES = 32; // of a node that are kept one by one
constexpr quint32 MAX_LIST = 200'000'000;

[[nodiscard]] size_t GetItemSize(char type)
{
    size_t size = 0;
    switch(type)
    {
    case 'b':
    case 'c':
        size = sizeof(quint8);
        break;
    case 'i':
    case 'f':
        size = sizeof(quint32);
        break;
    case 'l':
    case 'd':
        size = sizeof(quint64);
        break;
    default:
        ThrowDamaged();
    }
    return size;
}

void AddNumber(NFbxNode& node, double number, qint64 integer)
{
    node.numbers.push_back(number);
    if(node.values.size() < MAX_VALUES)
    {
        NFbxValue value;
        value.number = number;
        value.integer = integer;
        node.values.push_back(std::move(value));
    }
}

class NBinaryParser final
{
public:
    explicit NBinaryParser(const NFileReader& file)
        : file(file)
    {
    }

    [[nodiscard]] NFbxNode Parse()
    {
        constexpr quint64 VERSION_OFFSET = 23;
        constexpr quint32 WIDE_VERSION = 7500;
        this->pos = VERSION_OFFSET;
        this->isWide = Read<quint32>() >= WIDE_VERSION;
        NFbxNode root;
        while(this->pos < this->file.GetSize() && ReadNode(root, this->file.GetSize(), 0))
        {
        }
        return root;
    }

private:
    [[nodiscard]] const char* Take(size_t size)
    {
        constexpr size_t WINDOW_SIZE = 256 * 1024;
        if(this->pos < this->windowStart || this->pos + size > this->windowStart + static_cast<quint64>(this->window.size()))
        {
            this->window = this->file.Peek(this->pos, std::max(size, WINDOW_SIZE));
            this->windowStart = this->pos;
            if(static_cast<size_t>(this->window.size()) < size)
            {
                ThrowDamaged();
            }
        }
        const char* data = this->window.constData() + (this->pos - this->windowStart);
        this->pos += size;
        return data;
    }

    template <typename TNumber>
    [[nodiscard]] TNumber Read()
    {
        const TNumber number = qFromLittleEndian<TNumber>(Take(sizeof(TNumber)));
        return number;
    }

    [[nodiscard]] quint64 ReadSize()
    {
        const quint64 size = this->isWide ? Read<quint64>() : Read<quint32>();
        return size;
    }

    // Returns false for the empty node at the end of a list.
    bool ReadNode(NFbxNode& parent, quint64 limit, int depth)
    {
        const quint64 end = ReadSize();
        const quint64 count = ReadSize();
        const quint64 listSize = ReadSize();
        const quint8 nameSize = Read<quint8>();
        if(end == 0)
        {
            return false;
        }
        if(depth > MAX_DEPTH || end > limit || end < this->pos + nameSize || listSize > end - this->pos - nameSize || count > listSize)
        {
            ThrowDamaged();
        }
        NFbxNode node;
        node.name = QByteArray(Take(nameSize), nameSize);
        const quint64 valuesEnd = this->pos + listSize;
        for(quint64 index = 0; index < count; index++)
        {
            ReadValue(node, valuesEnd);
        }
        this->pos = valuesEnd;
        while(this->pos < end && ReadNode(node, end, depth + 1))
        {
        }
        this->pos = end;
        parent.children.push_back(std::move(node));
        return true;
    }

    void ReadValue(NFbxNode& node, quint64 end)
    {
        const char type = Read<char>();
        const auto addInteger = [&node](qint64 number)
        {
            AddNumber(node, static_cast<double>(number), number);
        };
        const auto addFloat = [&node](double number)
        {
            constexpr double MAX_INTEGER = 9e18;
            AddNumber(node, number, std::abs(number) < MAX_INTEGER ? static_cast<qint64>(number) : 0);
        };
        switch(type)
        {
        case 'Y':
            addInteger(Read<qint16>());
            break;
        case 'C':
        case 'B':
            addInteger(Read<quint8>());
            break;
        case 'I':
            addInteger(Read<qint32>());
            break;
        case 'L':
            addInteger(Read<qint64>());
            break;
        case 'F':
            addFloat(Read<float>());
            break;
        case 'D':
            addFloat(Read<double>());
            break;
        case 'S':
        case 'R':
        {
            NFbxValue value;
            const quint32 size = Read<quint32>();
            value.data = { this->pos, size };
            CheckEnd(size, end);
            if(type == 'S')
            {
                value.kind = NFbxValue::NKind::TEXT;
                value.text = QByteArray(Take(size), size);
            }
            else
            {
                value.kind = NFbxValue::NKind::BYTES;
                this->pos += size;
            }
            node.values.push_back(std::move(value));
            break;
        }
        default:
        {
            NFbxValue value;
            value.kind = NFbxValue::NKind::LIST;
            value.listType = type;
            value.count = Read<quint32>();
            value.isPacked = Read<quint32>() != 0;
            const quint32 size = Read<quint32>();
            value.data = { this->pos, value.isPacked ? size : value.count * GetItemSize(type) };
            CheckEnd(value.data.size, end);
            this->pos += value.data.size;
            node.values.push_back(std::move(value));
            break;
        }
        }
    }

    void CheckEnd(quint64 size, quint64 end) const
    {
        if(this->pos > end || size > end - this->pos)
        {
            ThrowDamaged();
        }
    }

    const NFileReader& file;
    quint64 pos = 0;
    bool isWide = false;
    QByteArray window;
    quint64 windowStart = 0;
};

class NTextParser final
{
public:
    explicit NTextParser(const QByteArray& text)
        : text(text)
    {
    }

    [[nodiscard]] NFbxNode Parse()
    {
        NFbxNode root;
        while(ReadNode(root, 0))
        {
        }
        return root;
    }

private:
    [[nodiscard]] char GetNext()
    {
        while(this->pos < this->text.size())
        {
            const char letter = this->text.at(this->pos);
            if(letter == ';')
            {
                const qsizetype end = this->text.indexOf('\n', this->pos);
                this->pos = end < 0 ? this->text.size() : end;
            }
            else if(letter != ' ' && letter != '\t' && letter != '\r' && letter != '\n')
            {
                return letter;
            }
            else
            {
                this->pos++;
            }
        }
        return '\0';
    }

    [[nodiscard]] QByteArray ReadWord()
    {
        const qsizetype start = this->pos;
        while(this->pos < this->text.size() && !QByteArrayView(" \t\r\n,:{};").contains(this->text.at(this->pos)))
        {
            this->pos++;
        }
        const QByteArray word = this->text.sliced(start, this->pos - start);
        return word;
    }

    // Returns false at the end of a list.
    bool ReadNode(NFbxNode& parent, int depth)
    {
        const char first = GetNext();
        if(first == '}')
        {
            this->pos++;
            return false;
        }
        if(first == '\0')
        {
            return false;
        }
        NFbxNode node;
        node.name = ReadWord();
        if(depth > MAX_DEPTH || node.name.isEmpty() || GetNext() != ':')
        {
            ThrowDamaged();
        }
        this->pos++;
        ReadValues(node);
        if(GetNext() == '{')
        {
            this->pos++;
            while(ReadNode(node, depth + 1))
            {
            }
        }
        parent.children.push_back(std::move(node));
        return true;
    }

    void ReadValues(NFbxNode& node)
    {
        bool isAfterComma = true;
        while(true)
        {
            const char letter = GetNext();
            if(letter == ',')
            {
                this->pos++;
                isAfterComma = true;
                continue;
            }
            if(!isAfterComma || letter == '\0' || letter == '{' || letter == '}')
            {
                return;
            }
            if(letter == '"')
            {
                const qsizetype end = this->text.indexOf('"', this->pos + 1);
                if(end < 0)
                {
                    ThrowDamaged();
                }
                NFbxValue value;
                value.kind = NFbxValue::NKind::TEXT;
                value.text = this->text.sliced(this->pos + 1, end - this->pos - 1);
                node.values.push_back(std::move(value));
                this->pos = end + 1;
            }
            else
            {
                const qsizetype start = this->pos;
                const QByteArray word = ReadWord();
                if(GetNext() == ':' || word.isEmpty())
                {
                    this->pos = start; // the next node, after a node without values
                    return;
                }
                bool isNumber = false;
                const qint64 integer = word.toLongLong(&isNumber);
                const double number = isNumber ? static_cast<double>(integer) : word.toDouble(&isNumber);
                if(isNumber)
                {
                    AddNumber(node, number, integer);
                }
                else
                {
                    NFbxValue value; // "*24", or a letter such as Y
                    value.kind = NFbxValue::NKind::TEXT;
                    value.text = word;
                    node.values.push_back(std::move(value));
                }
            }
            isAfterComma = false;
        }
    }

    const QByteArray& text;
    qsizetype pos = 0;
};

template <typename TNumber>
void AddItems(std::vector<double>& numbers, const QByteArray& data)
{
    numbers.reserve(static_cast<size_t>(data.size()) / sizeof(TNumber));
    for(qsizetype offset = 0; offset + static_cast<qsizetype>(sizeof(TNumber)) <= data.size(); offset += sizeof(TNumber))
    {
        numbers.push_back(static_cast<double>(qFromLittleEndian<TNumber>(data.constData() + offset)));
    }
}

void AddNodeText(QByteArray& out, const NFbxNode& node, int depth)
{
    const QByteArray indent(depth, '\t');
    out += indent + node.name + ":";
    bool isFirst = true;
    for(const NFbxValue& value : node.values)
    {
        out += isFirst ? " " : ", ";
        isFirst = false;
        switch(value.kind)
        {
        case NFbxValue::NKind::NUMBER:
            out += value.number == static_cast<double>(value.integer) ? QByteArray::number(value.integer) : QByteArray::number(value.number);
            break;
        case NFbxValue::NKind::TEXT:
        {
            // "Name", 0, 1, "Class" stands for Class::Name.
            const qsizetype mark = value.text.indexOf(QByteArrayView("\0\1", 2));
            out += '"' + (mark < 0 ? value.text : value.text.mid(mark + 2) + "::" + value.text.left(mark)) + '"';
            break;
        }
        case NFbxValue::NKind::LIST:
            out += '*' + QByteArray::number(value.count);
            break;
        case NFbxValue::NKind::BYTES:
            out += '<' + QByteArray::number(value.data.size) + " bytes>";
            break;
        }
    }
    if(node.children.empty())
    {
        out += "\r\n";
        return;
    }
    out += " {\r\n";
    for(const NFbxNode& child : node.children)
    {
        AddNodeText(out, child, depth + 1);
    }
    out += indent + "}\r\n";
}

}

const NFbxNode* NFbxNode::Find(QByteArrayView child) const
{
    const auto found = std::ranges::find(this->children, child, &NFbxNode::name);
    return found == this->children.end() ? nullptr : &*found;
}

QByteArray NFbxNode::GetText(QByteArrayView child) const
{
    const NFbxNode* const node = Find(child);
    return node == nullptr || node->values.empty() ? QByteArray() : node->values.front().text;
}

NFbxTree::NFbxTree(NFileReaderPtr file)
    : file(std::move(file))
{
    if(IsBinary(this->file->Peek(0, HEAD_SIZE)))
    {
        this->root = NBinaryParser(*this->file).Parse();
    }
    else
    {
        const QByteArray text = NDocumentFiles::Read(*this->file);
        this->root = NTextParser(text).Parse();
    }
}

bool NFbxTree::IsMatch(const QByteArray& head)
{
    const bool isText = head.trimmed().startsWith(';') && (head.contains("FBX") || head.contains("FBXHeaderExtension"));
    const bool isMatch = IsBinary(head) || isText || head.trimmed().startsWith("FBXHeaderExtension");
    return isMatch;
}

bool NFbxTree::IsBinary(const QByteArray& head)
{
    const bool isBinary = head.startsWith(MAGIC);
    return isBinary;
}

const NFbxNode& NFbxTree::GetRoot() const
{
    return this->root;
}

std::vector<double> NFbxTree::ReadNumbers(const NFbxNode& node) const
{
    std::vector<double> numbers;
    const NFbxNode* const inner = node.Find("a"); // in newer text files
    if(node.values.empty() || node.values.front().kind != NFbxValue::NKind::LIST)
    {
        numbers = inner == nullptr ? node.numbers : inner->numbers;
        return numbers;
    }
    const NFbxValue& list = node.values.front();
    const size_t itemSize = GetItemSize(list.listType);
    if(list.count > MAX_LIST)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray data;
    if(list.isPacked)
    {
        const quint64 size = quint64{ list.count } * itemSize;
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NFileSource>(this->file, list.data.offset, list.data.size));
        data = NGamePack::ReadAll(*source, size);
        if(static_cast<quint64>(data.size()) != size)
        {
            ThrowDamaged();
        }
    }
    else
    {
        data = this->file->ReadBlock(list.data.offset, list.data.size);
    }
    switch(list.listType)
    {
    case 'd':
        AddItems<double>(numbers, data);
        break;
    case 'f':
        AddItems<float>(numbers, data);
        break;
    case 'l':
        AddItems<qint64>(numbers, data);
        break;
    case 'i':
        AddItems<qint32>(numbers, data);
        break;
    default:
        AddItems<quint8>(numbers, data);
        break;
    }
    return numbers;
}

QByteArray NFbxTree::MakeText() const
{
    QByteArray text;
    for(const NFbxNode& node : this->root.children)
    {
        AddNodeText(text, node, 0);
    }
    return text;
}

}
