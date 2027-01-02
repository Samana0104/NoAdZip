#include "NPythonValue.h"

#include "NArchiveError.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

class NPythonParser final
{
public:
    explicit NPythonParser(const QByteArray& data)
        : parser(data)
    {
    }

    [[nodiscard]] NPythonValue Read(int depth = 0)
    {
        constexpr quint8 KEEP_FLAG = 0x80;
        constexpr int MAX_DEPTH = 16;
        constexpr char END = '0';
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        const quint8 mark = this->parser.ReadU8();
        const bool isKept = (mark & KEEP_FLAG) != 0;
        const size_t place = this->kept.size();
        if(isKept)
        {
            this->kept.emplace_back(); // the number is taken before the inner values get theirs
        }
        NPythonValue value;
        switch(static_cast<char>(mark & ~KEEP_FLAG))
        {
        case 'N':
        case 'F':
        case '0':
        {
            break;
        }
        case 'T':
        {
            value.number = 1;
            break;
        }
        case 'i':
        {
            value.number = static_cast<qint32>(this->parser.ReadLe32());
            break;
        }
        case 'I':
        {
            value.number = static_cast<qint64>(this->parser.ReadLe64());
            break;
        }
        case 's': // bytes
        case 't':
        case 'a':
        case 'A':
        case 'u':
        {
            value.text = NNameDecoder::Decode(this->parser.ReadBytes(this->parser.ReadLe32()));
            break;
        }
        case 'z':
        case 'Z':
        {
            value.text = QString::fromLatin1(this->parser.ReadBytes(this->parser.ReadU8()));
            break;
        }
        case 'r':
        case 'R':
        {
            const quint32 number = this->parser.ReadLe32();
            if(number >= this->kept.size() || !this->kept[number].items.empty())
            {
                ThrowDamaged(); // lists are never used twice
            }
            value = this->kept[number];
            break;
        }
        case ')':
        {
            ReadItems(this->parser.ReadU8(), depth, value);
            break;
        }
        case '(':
        case '[':
        {
            ReadItems(this->parser.ReadLe32(), depth, value);
            break;
        }
        case '{':
        {
            while(this->parser.GetLeft() > 0 && PeekMark() != END)
            {
                value.items.push_back(Read(depth + 1));
                value.items.push_back(Read(depth + 1));
            }
            break;
        }
        default:
        {
            ThrowUnsupported(QStringLiteral("Python, %1").arg(mark));
        }
        }
        if(isKept)
        {
            this->kept[place] = value;
        }
        return value;
    }

private:
    void ReadItems(quint32 count, int depth, NPythonValue& value)
    {
        if(count > this->parser.GetLeft())
        {
            ThrowDamaged();
        }
        for(quint32 index = 0; index < count; index++)
        {
            value.items.push_back(Read(depth + 1));
        }
    }

    [[nodiscard]] char PeekMark()
    {
        const quint64 position = this->parser.GetPos();
        const char mark = static_cast<char>(this->parser.ReadU8());
        this->parser.Seek(position);
        return mark;
    }

    NByteParser parser;
    std::vector<NPythonValue> kept;
};

}

NPythonValue NPythonValue::Read(const QByteArray& data)
{
    NPythonValue value = NPythonParser(data).Read();
    return value;
}

}
