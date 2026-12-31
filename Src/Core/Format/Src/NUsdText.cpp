#include "NUsdText.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] bool IsSpace(char letter)
{
    return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n' || letter == ';';
}

[[nodiscard]] bool IsQuote(char letter)
{
    return letter == '"' || letter == '\'';
}

// Moves over the words, texts, and brackets of a file.
class NScanner final
{
public:
    explicit NScanner(QByteArrayView text)
        : text(text)
    {
    }

    // The next letter that has a meaning, or zero at the end
    [[nodiscard]] char Peek()
    {
        while(this->pos < this->text.size())
        {
            const char letter = this->text[this->pos];
            if(letter == '#')
            {
                const qsizetype end = this->text.indexOf('\n', this->pos);
                this->pos = end < 0 ? this->text.size() : end;
            }
            else if(IsSpace(letter))
            {
                this->pos++;
            }
            else
            {
                return letter;
            }
        }
        return '\0';
    }

    void Skip(qsizetype count = 1)
    {
        this->pos = std::min(this->pos + count, this->text.size());
    }

    // Takes one value: a word, a text, a path, or everything between two brackets.
    [[nodiscard]] QByteArrayView Take()
    {
        const char letter = Peek();
        const qsizetype start = this->pos;
        if(IsQuote(letter))
        {
            const QByteArray mark(3, letter);
            const bool isLong = this->text.sliced(start).startsWith(mark);
            const qsizetype markSize = isLong ? mark.size() : 1;
            this->pos += markSize;
            while(this->pos < this->text.size() && !this->text.sliced(this->pos).startsWith(isLong ? QByteArrayView(mark) : QByteArrayView(mark).first(1)))
            {
                this->pos += this->text[this->pos] == '\\' ? 2 : 1;
            }
            Skip(markSize);
        }
        else if(letter == '@')
        {
            const QByteArrayView mark = this->text.sliced(start).startsWith("@@@") ? QByteArrayView("@@@") : QByteArrayView("@");
            const qsizetype end = this->text.indexOf(mark, start + mark.size());
            this->pos = end < 0 ? this->text.size() : end + mark.size();
        }
        else if(letter == '<')
        {
            const qsizetype end = this->text.indexOf('>', start);
            this->pos = end < 0 ? this->text.size() : end + 1;
        }
        else if(letter == '(' || letter == '[' || letter == '{')
        {
            TakeBrackets();
        }
        else
        {
            Skip();
            while(this->pos < this->text.size() && !IsBreak(this->text[this->pos]))
            {
                this->pos++;
            }
        }
        return this->text.sliced(std::min(start, this->text.size()), std::min(this->pos, this->text.size()) - std::min(start, this->text.size()));
    }

private:
    [[nodiscard]] static bool IsBreak(char letter)
    {
        return IsSpace(letter) || IsQuote(letter) || QByteArrayView("()[]{}=,<@#").contains(letter);
    }

    void TakeBrackets()
    {
        int depth = 0;
        do
        {
            const char letter = Peek();
            if(letter == '\0')
            {
                ThrowDamaged();
            }
            if(letter == '(' || letter == '[' || letter == '{')
            {
                depth++;
                Skip();
            }
            else if(letter == ')' || letter == ']' || letter == '}')
            {
                depth--;
                Skip();
            }
            else
            {
                static_cast<void>(Take());
            }
        } while(depth > 0);
    }

    QByteArrayView text;
    qsizetype pos = 0;
};

[[nodiscard]] QByteArray RemoveMarks(QByteArrayView text)
{
    constexpr qsizetype LONG_MARK = 3;
    const char mark = text.isEmpty() ? '\0' : text.front();
    qsizetype size = 0;
    if(IsQuote(mark) || mark == '@')
    {
        const bool isLong = text.size() >= LONG_MARK * 2 && text[1] == mark && text[2] == mark;
        size = isLong ? LONG_MARK : 1;
    }
    else if(mark == '<')
    {
        size = 1;
    }
    const QByteArray inner = text.size() >= size * 2 ? text.sliced(size, text.size() - size * 2).toByteArray() : QByteArray();
    return inner;
}

[[nodiscard]] NUsdValue ReadValue(QByteArrayView text)
{
    NUsdValue value;
    qsizetype pos = 0;
    // The brackets have no meaning here, because the type says how large each item is.
    while(pos < text.size())
    {
        const char letter = text[pos];
        if(IsSpace(letter) || QByteArrayView("()[],").contains(letter))
        {
            pos++;
            continue;
        }
        NScanner scanner(text.sliced(pos));
        const QByteArrayView word = scanner.Take();
        if(IsQuote(letter) || letter == '@' || letter == '<')
        {
            value.texts.push_back(RemoveMarks(word));
        }
        else
        {
            bool isNumber = false;
            const double number = word.toDouble(&isNumber);
            if(isNumber)
            {
                value.numbers.push_back(number);
            }
        }
        pos += word.data() - (text.data() + pos) + word.size();
    }
    return value;
}

class NTextReader final
{
public:
    explicit NTextReader(QByteArray data)
        : data(std::move(data))
        , scanner(this->data)
    {
    }

    [[nodiscard]] std::vector<NUsdPrim> Read()
    {
        if(this->scanner.Peek() == '(')
        {
            static_cast<void>(this->scanner.Take());
        }
        ReadBody(std::nullopt, {}, 0);
        return std::move(this->prims);
    }

private:
    // Everything up to the closing bracket. path: where the things in it belong
    void ReadBody(const std::optional<size_t>& parent, const QByteArray& path, int depth)
    {
        constexpr int MAX_DEPTH = 200;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        while(true)
        {
            const char letter = this->scanner.Peek();
            if(letter == '\0' || letter == '}')
            {
                this->scanner.Skip();
                break;
            }
            const QByteArrayView word = this->scanner.Take();
            if(word == "def" || word == "over" || word == "class")
            {
                ReadPrim(parent, path, depth);
            }
            else if(word == "variantSet")
            {
                ReadVariants(parent, path, depth);
            }
            else if(word == "reorder")
            {
                static_cast<void>(this->scanner.Take());
                SkipValue();
            }
            else
            {
                ReadProperty(parent, word);
            }
        }
    }

    void ReadPrim(const std::optional<size_t>& parent, const QByteArray& path, int depth)
    {
        NUsdPrim prim;
        prim.parent = parent;
        if(!IsQuote(this->scanner.Peek()))
        {
            prim.type = this->scanner.Take().toByteArray();
        }
        prim.name = RemoveMarks(this->scanner.Take());
        prim.path = path + '/' + prim.name;
        const QByteArray inner = prim.path;
        const size_t number = this->prims.size();
        this->prims.push_back(std::move(prim));
        SkipDetails();
        if(this->scanner.Peek() == '{')
        {
            this->scanner.Skip();
            ReadBody(number, inner, depth + 1);
        }
    }

    // All of the variants are read.
    void ReadVariants(const std::optional<size_t>& parent, const QByteArray& path, int depth)
    {
        const QByteArray set = RemoveMarks(this->scanner.Take());
        while(this->scanner.Peek() == '=')
        {
            this->scanner.Skip();
        }
        if(this->scanner.Peek() != '{')
        {
            return;
        }
        this->scanner.Skip();
        while(IsQuote(this->scanner.Peek()))
        {
            const QByteArray choice = RemoveMarks(this->scanner.Take());
            SkipDetails();
            if(this->scanner.Peek() == '{')
            {
                this->scanner.Skip();
                ReadBody(parent, path + '{' + set + '=' + choice + '}', depth + 1);
            }
        }
        this->scanner.Skip(); // the closing bracket
    }

    void ReadProperty(const std::optional<size_t>& parent, QByteArrayView word)
    {
        static const QByteArrayList WORDS = QByteArray("custom uniform varying config add append prepend delete reorder").split(' ');
        while(WORDS.contains(word))
        {
            static_cast<void>(this->scanner.Peek());
            word = this->scanner.Take();
        }
        QByteArray type = word.toByteArray();
        if(this->scanner.Peek() == '[')
        {
            static_cast<void>(this->scanner.Take());
            type += "[]";
        }
        const QByteArray full = this->scanner.Take().toByteArray();
        const bool isConnection = full.endsWith(".connect");
        const bool hasTimes = full.endsWith(".timeSamples");
        const QByteArray name = full.left(full.indexOf('.') < 0 ? full.size() : full.indexOf('.'));
        NUsdProperty unused;
        NUsdProperty& property = parent.has_value() ? this->prims[*parent].properties[name] : unused;
        property.type = type;
        if(this->scanner.Peek() == '=')
        {
            this->scanner.Skip();
            QByteArrayView value = this->scanner.Take();
            if(isConnection || type == "rel")
            {
                property.targets = ReadValue(value).texts;
            }
            else if(!hasTimes || property.read == nullptr)
            {
                if(hasTimes)
                {
                    value = GetFirstTime(value);
                }
                const qsizetype start = value.isEmpty() ? 0 : value.data() - this->data.constData();
                property.read = [data = this->data, start, size = value.size()]
                {
                    NUsdValue read = ReadValue(QByteArrayView(data).sliced(start, size));
                    return read;
                };
            }
        }
        if(this->scanner.Peek() == '(')
        {
            NScanner details(this->scanner.Take().sliced(1));
            while(details.Peek() != '\0')
            {
                if(details.Take() == "interpolation" && details.Peek() == '=')
                {
                    details.Skip();
                    static_cast<void>(details.Peek());
                    property.interpolation = RemoveMarks(details.Take());
                }
            }
        }
    }

    // { 1: value, 2: value }
    [[nodiscard]] static QByteArrayView GetFirstTime(QByteArrayView times)
    {
        QByteArrayView value;
        const qsizetype mark = times.indexOf(':');
        if(mark >= 0)
        {
            NScanner scanner(times.sliced(mark + 1));
            value = scanner.Take();
        }
        return value;
    }

    // The part in round brackets behind a name
    void SkipDetails()
    {
        if(this->scanner.Peek() == '(')
        {
            static_cast<void>(this->scanner.Take());
        }
    }

    void SkipValue()
    {
        if(this->scanner.Peek() == '=')
        {
            this->scanner.Skip();
            static_cast<void>(this->scanner.Take());
        }
    }

    QByteArray data;
    NScanner scanner;
    std::vector<NUsdPrim> prims;
};

}

std::vector<NUsdPrim> NUsdText::Read(const NFileReaderPtr& file)
{
    std::vector<NUsdPrim> prims = NTextReader(NDocumentFiles::Read(*file)).Read();
    return prims;
}

}
