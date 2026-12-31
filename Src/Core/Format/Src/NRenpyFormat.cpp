#include "NRenpyFormat.h"

#include <QHash>

#include "NFileSource.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

// The list of the pack is a Python object in the format "pickle". This reads the few kinds of values that such lists have.
// It only builds data. Nothing in the pack is ever run.
class NPickleReader final
{
public:
    struct NValue;
    using NValuePtr = NValue*; // valid as long as the reader
    struct NValue
    {
        QByteArray text;
        qint64 number = 0;
        std::vector<NValuePtr> items; // of lists and tuples. Dictionaries have keys and values in turn.
        bool isMark = false;
    };

    explicit NPickleReader(const QByteArray& data)
        : bytes(data)
    {
    }

    [[nodiscard]] NValuePtr Read()
    {
        while(true)
        {
            const char code = static_cast<char>(this->bytes.ReadU8());
            if(code == '.')
            {
                break;
            }
            RunCode(code);
        }
        const NValuePtr value = Pop();
        return value;
    }

private:
    void RunCode(char code)
    {
        switch(code)
        {
        case '\x80': // version
            this->bytes.Skip(1);
            break;
        case '\x95': // size of the following part
            this->bytes.Skip(sizeof(quint64));
            break;
        case '(':
            Push()->isMark = true;
            break;
        case '}':
        case ']':
        case ')':
        case 'N':
            Push();
            break;
        case 'X':
        case 'T':
        case 'B':
            PushText(this->bytes.ReadLe32());
            break;
        case '\x8C':
        case 'U':
        case 'C':
            PushText(this->bytes.ReadU8());
            break;
        case 'J':
            Push()->number = static_cast<qint32>(this->bytes.ReadLe32());
            break;
        case 'K':
            Push()->number = this->bytes.ReadU8();
            break;
        case 'M':
            Push()->number = this->bytes.ReadLe16();
            break;
        case '\x8A':
            PushLong(this->bytes.ReadU8());
            break;
        case '\x85':
        case '\x86':
        case '\x87':
            PushTuple(static_cast<size_t>(static_cast<quint8>(code) - 0x84));
            break;
        case 't':
        case 'l':
        {
            std::vector<NValuePtr> items = PopToMark();
            Push()->items = std::move(items);
            break;
        }
        case 'a':
        {
            const NValuePtr item = Pop();
            Top()->items.push_back(item);
            break;
        }
        case 's':
        {
            const NValuePtr value = Pop();
            const NValuePtr key = Pop();
            Top()->items.push_back(key);
            Top()->items.push_back(value);
            break;
        }
        case 'e':
        case 'u':
        {
            const std::vector<NValuePtr> items = PopToMark();
            const NValuePtr target = Top();
            target->items.insert(target->items.end(), items.begin(), items.end());
            break;
        }
        case 'c': // the name of a function. Python 3 writes bytes as a call that encodes a text.
            SkipLine();
            SkipLine();
            Push();
            break;
        case 'R':
        {
            const NValuePtr arguments = Pop();
            static_cast<void>(Pop());
            if(arguments->items.empty())
            {
                Push();
            }
            else
            {
                this->stack.push_back(arguments->items.front());
            }
            break;
        }
        case 'q':
            this->memo.insert(this->bytes.ReadU8(), Top());
            break;
        case 'r':
            this->memo.insert(this->bytes.ReadLe32(), Top());
            break;
        case '\x94':
            this->memo.insert(static_cast<quint32>(this->memo.size()), Top());
            break;
        case 'h':
            this->stack.push_back(Recall(this->bytes.ReadU8()));
            break;
        case 'j':
            this->stack.push_back(Recall(this->bytes.ReadLe32()));
            break;
        default:
            ThrowUnsupported(QStringLiteral("RPA index"));
        }
    }

    NValuePtr Push()
    {
        this->values.emplace_back();
        this->stack.push_back(&this->values.back());
        return this->stack.back();
    }

    void PushText(quint64 size)
    {
        QByteArray text = this->bytes.ReadBytes(size);
        Push()->text = std::move(text);
    }

    void PushLong(quint8 size)
    {
        if(size > sizeof(qint64))
        {
            ThrowDamaged();
        }
        quint64 number = 0;
        for(quint8 index = 0; index < size; index++)
        {
            number |= static_cast<quint64>(this->bytes.ReadU8()) << (8 * index);
        }
        Push()->number = static_cast<qint64>(number);
    }

    void PushTuple(size_t count)
    {
        std::vector<NValuePtr> items(count);
        for(size_t index = count; index > 0; index--)
        {
            items[index - 1] = Pop();
        }
        Push()->items = std::move(items);
    }

    [[nodiscard]] NValuePtr Top() const
    {
        if(this->stack.empty())
        {
            ThrowDamaged();
        }
        return this->stack.back();
    }

    NValuePtr Pop()
    {
        NValuePtr value = Top();
        this->stack.pop_back();
        return value;
    }

    [[nodiscard]] std::vector<NValuePtr> PopToMark()
    {
        std::vector<NValuePtr> items;
        for(NValuePtr value = Pop(); !value->isMark; value = Pop())
        {
            items.push_back(value);
        }
        std::ranges::reverse(items);
        return items;
    }

    [[nodiscard]] NValuePtr Recall(quint32 key) const
    {
        const NValuePtr value = this->memo.value(key);
        if(!value)
        {
            ThrowDamaged();
        }
        return value;
    }

    void SkipLine()
    {
        while(this->bytes.ReadU8() != '\n')
        {
            // the name does not matter
        }
    }

    NByteParser bytes;
    std::deque<NValue> values; // owns everything, because values can refer to each other in circles
    std::vector<NValuePtr> stack;
    QHash<quint32, NValuePtr> memo;
};

using NValuePtr = NPickleReader::NValuePtr;

struct NPackHeader
{
    quint64 offset = 0;
    quint32 key = 0;
};

[[nodiscard]] NPackHeader ReadHeader(const NFileReader& file)
{
    constexpr size_t MAX_LINE = 256;
    constexpr int HEX = 16;
    const QByteArray line = file.Peek(0, MAX_LINE).split('\n').constFirst().trimmed();
    const QList<QByteArray> parts = line.split(' ');
    if(parts.size() < 2)
    {
        ThrowDamaged();
    }
    NPackHeader header;
    bool isValid = false;
    header.offset = parts.at(1).toULongLong(&isValid, HEX);
    // Version 3.2 has one more number before the keys.
    const qsizetype firstKey = parts.at(0) == "RPA-3.2" ? 3 : 2;
    for(qsizetype index = firstKey; index < parts.size() && isValid; index++)
    {
        header.key ^= parts.at(index).toUInt(&isValid, HEX);
    }
    if(!isValid || header.offset >= file.GetSize())
    {
        ThrowDamaged();
    }
    return header;
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, const QByteArray& name, const NPickleReader::NValue& pieces, quint32 key)
{
    std::vector<NStreamPart> parts;
    quint64 total = 0;
    for(const NValuePtr& piece : pieces.items)
    {
        if(piece->items.size() < 2)
        {
            ThrowDamaged();
        }
        const quint64 offset = static_cast<quint64>(piece->items[0]->number ^ key);
        const quint64 size = static_cast<quint64>(piece->items[1]->number ^ key);
        const QByteArray start = piece->items.size() > 2 ? piece->items[2]->text : QByteArray();
        const quint64 startSize = static_cast<quint64>(start.size());
        if(startSize > size || offset > file->GetSize() || size - startSize > file->GetSize() - offset)
        {
            ThrowDamaged();
        }
        if(startSize > 0)
        {
            parts.push_back({ [start]
                              {
                                  NSourcePtr source = std::make_unique<NMemorySource>(start);
                                  return source;
                              },
                              startSize, std::nullopt });
        }
        parts.push_back({ [file, offset, rest = size - startSize]
                          {
                              NSourcePtr source = std::make_unique<NFileSource>(file, offset, rest);
                              return source;
                          },
                          size - startSize, std::nullopt });
        total += size;
    }
    NArchiveEntry entry;
    entry.path = NGamePack::CleanPath(name);
    entry.size = static_cast<qint64>(total);
    reader.AddFile(std::move(entry), total, std::nullopt, [parts]
                   {
                       NSourcePtr source = std::make_unique<NJoinedSource>(parts);
                       return source;
                   });
}

}

QStringList NRenpyFormat::GetSuffixes() const
{
    return { QStringLiteral("rpa") };
}

bool NRenpyFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, 8);
    const bool isMatch = head == "RPA-2.0 " || head == "RPA-3.0 " || head == "RPA-3.2 ";
    return isMatch;
}

NArchiveReaderPtr NRenpyFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
    const NPackHeader header = ReadHeader(*file);
    const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NFileSource>(file, header.offset, file->GetSize() - header.offset));
    NPickleReader pickle(NGamePack::ReadAll(*source, MAX_LIST_SIZE));
    const NValuePtr list = pickle.Read();
    auto reader = std::make_unique<NPackedReader>();
    for(size_t index = 0; index + 1 < list->items.size(); index += 2)
    {
        AddItem(*reader, file, list->items[index]->text, *list->items[index + 1], header.key);
    }
    return reader;
}

}
