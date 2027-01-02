#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 64;

[[nodiscard]] bool IsBorder(const char letter)
{
    return letter == '(' || letter == ')' || letter == '<' || letter == '>' || letter == '[' || letter == ']' || letter == '{' || letter == '}' || letter == '/' || letter == '%';
}

[[nodiscard]] bool IsDigit(const char letter)
{
    return letter >= '0' && letter <= '9';
}

// Returns -1 for other letters
[[nodiscard]] int GetHexDigit(const char letter)
{
    constexpr int TEN = 10;
    int digit = -1;
    if(IsDigit(letter))
    {
        digit = letter - '0';
    }
    else if(letter >= 'a' && letter <= 'f')
    {
        digit = letter - 'a' + TEN;
    }
    else if(letter >= 'A' && letter <= 'F')
    {
        digit = letter - 'A' + TEN;
    }
    return digit;
}

}

NPdfParser::NPdfParser(QByteArray data, const qsizetype pos)
    : data(std::move(data))
    , pos(pos)
{
}

bool NPdfParser::IsSpace(const char letter)
{
    return letter == ' ' || letter == '\n' || letter == '\r' || letter == '\t' || letter == '\f' || letter == '\0';
}

qsizetype NPdfParser::GetPos() const
{
    return this->pos;
}

void NPdfParser::Seek(const qsizetype newPos)
{
    this->pos = std::clamp<qsizetype>(newPos, 0, this->data.size());
}

char NPdfParser::Peek(const qsizetype ahead) const
{
    return this->pos + ahead < this->data.size() ? this->data.at(this->pos + ahead) : '\0';
}

void NPdfParser::SkipSpace()
{
    while(this->pos < this->data.size())
    {
        if(Peek() == '%')
        {
            while(this->pos < this->data.size() && Peek() != '\n' && Peek() != '\r')
            {
                this->pos++;
            }
        }
        else if(IsSpace(Peek()))
        {
            this->pos++;
        }
        else
        {
            break;
        }
    }
}

NPdfValue NPdfParser::Read(const bool hasLinks)
{
    const NPdfValue value = ReadValue(hasLinks, 0);
    return value;
}

NPdfValue NPdfParser::ReadValue(const bool hasLinks, const int depth)
{
    SkipSpace();
    NPdfValue value;
    const char first = Peek();
    if(this->pos >= this->data.size())
    {
        value = NPdfValue(NPdfKind::FINISH);
    }
    else if(IsDigit(first) || first == '+' || first == '-' || first == '.')
    {
        value = ReadNumber(hasLinks);
    }
    else if(first == '/')
    {
        value = ReadName();
    }
    else if(first == '(')
    {
        value = ReadText();
    }
    else if(first == '<' && Peek(1) != '<')
    {
        value = ReadHexText();
    }
    else if((first == '<' || first == '[') && depth < MAX_DEPTH)
    {
        const bool isMap = first == '<';
        this->pos += isMap ? 2 : 1;
        value = ReadItems(isMap, hasLinks, depth + 1);
    }
    else
    {
        value = ReadWord();
    }
    return value;
}

NPdfValue NPdfParser::ReadItems(const bool isMap, const bool hasLinks, const int depth)
{
    std::vector<NPdfValue> items;
    while(true)
    {
        const qsizetype start = this->pos;
        NPdfValue item = ReadValue(hasLinks, depth);
        const bool isEnd = item.GetKind() == NPdfKind::FINISH || item.IsWord(isMap ? ">>" : "]");
        if(isEnd)
        {
            break;
        }
        if(item.IsWord("endobj") || item.IsWord("stream") || item.IsWord("endstream"))
        {
            this->pos = start; // the end is missing
            break;
        }
        const bool isKey = isMap && items.size() % 2 == 0;
        if(!isKey || item.GetKind() == NPdfKind::NAME)
        {
            const bool isNothing = item.GetKind() == NPdfKind::WORD;
            items.push_back(isNothing ? NPdfValue() : std::move(item));
        }
    }
    return { isMap ? NPdfKind::MAP : NPdfKind::LIST, std::move(items) };
}

std::optional<quint32> NPdfParser::ReadInteger()
{
    constexpr quint64 TEN = 10;
    constexpr quint64 LIMIT = std::numeric_limits<quint32>::max();
    quint64 number = 0;
    const qsizetype start = this->pos;
    while(IsDigit(Peek()) && number <= LIMIT)
    {
        number = number * TEN + static_cast<quint64>(Peek() - '0');
        this->pos++;
    }
    const bool isNumber = this->pos > start && number <= LIMIT && !IsDigit(Peek());
    return isNumber ? std::optional(static_cast<quint32>(number)) : std::nullopt;
}

NPdfValue NPdfParser::ReadNumber(const bool hasLinks)
{
    constexpr double TEN = 10;
    const qsizetype start = this->pos;
    if(hasLinks && IsDigit(Peek()))
    {
        // 12 0 R
        const std::optional<quint32> object = ReadInteger();
        const bool hasGap = IsSpace(Peek());
        SkipSpace();
        const std::optional<quint32> generation = ReadInteger();
        SkipSpace();
        const bool isLink = object && generation && hasGap && Peek() == 'R' && (this->pos + 1 >= this->data.size() || IsSpace(Peek(1)) || IsBorder(Peek(1)));
        if(isLink)
        {
            this->pos++;
            const NPdfValue link = NPdfValue::MakeLink(*object, *generation);
            return link;
        }
        this->pos = start;
    }
    bool isNegative = false;
    while(Peek() == '-' || Peek() == '+')
    {
        isNegative = isNegative || Peek() == '-';
        this->pos++;
    }
    double number = 0;
    double scale = 0;
    for(char letter = Peek(); IsDigit(letter) || letter == '.' || letter == '-'; letter = Peek())
    {
        if(letter == '.')
        {
            scale = scale == 0 ? 1 : scale;
        }
        else if(letter != '-')
        {
            number = number * TEN + (letter - '0');
            scale *= TEN;
        }
        this->pos++;
    }
    number = scale > 1 ? number / scale : number;
    number = std::isfinite(number) ? number : 0;
    return NPdfValue(NPdfKind::NUMBER, isNegative ? -number : number);
}

NPdfValue NPdfParser::ReadName()
{
    constexpr int HEX = 16;
    QByteArray name;
    this->pos++;
    while(this->pos < this->data.size() && !IsSpace(Peek()) && !IsBorder(Peek()))
    {
        const int high = Peek() == '#' ? GetHexDigit(Peek(1)) : -1;
        const int low = high >= 0 ? GetHexDigit(Peek(2)) : -1;
        name += low >= 0 ? static_cast<char>(high * HEX + low) : Peek();
        this->pos += low >= 0 ? 3 : 1;
    }
    return { NPdfKind::NAME, std::move(name) };
}

NPdfValue NPdfParser::ReadText()
{
    constexpr int OCTAL_DIGITS = 3;
    constexpr int OCTAL = 8;
    QByteArray text;
    int depth = 0;
    while(this->pos < this->data.size())
    {
        char letter = Peek();
        this->pos++;
        if(letter == '(' && depth++ == 0)
        {
            continue;
        }
        if(letter == ')' && --depth == 0)
        {
            break;
        }
        if(letter == '\\')
        {
            letter = Peek();
            this->pos++;
            constexpr std::string_view MARKS = "nrtbf";
            constexpr std::string_view VALUES = "\n\r\t\b\f";
            const size_t mark = MARKS.find(letter);
            if(mark != std::string_view::npos)
            {
                letter = VALUES[mark];
            }
            else if(letter >= '0' && letter < '0' + OCTAL)
            {
                int number = letter - '0';
                for(int digit = 1; digit < OCTAL_DIGITS && Peek() >= '0' && Peek() < '0' + OCTAL; digit++)
                {
                    number = number * OCTAL + (Peek() - '0');
                    this->pos++;
                }
                letter = static_cast<char>(number);
            }
            else if(letter == '\r' || letter == '\n')
            {
                // The line goes on.
                this->pos += letter == '\r' && Peek() == '\n' ? 1 : 0;
                continue;
            }
        }
        text += letter;
    }
    return { NPdfKind::TEXT, std::move(text) };
}

NPdfValue NPdfParser::ReadHexText()
{
    constexpr unsigned DIGIT_BITS = 4;
    QByteArray text;
    int high = -1;
    this->pos++;
    while(this->pos < this->data.size() && Peek() != '>')
    {
        const int digit = GetHexDigit(Peek());
        this->pos++;
        if(digit >= 0 && high >= 0)
        {
            text += static_cast<char>(high << DIGIT_BITS | digit);
            high = -1;
        }
        else if(digit >= 0)
        {
            high = digit;
        }
    }
    this->pos++;
    if(high >= 0)
    {
        text += static_cast<char>(high << DIGIT_BITS);
    }
    return { NPdfKind::TEXT, std::move(text) };
}

NPdfValue NPdfParser::ReadWord()
{
    const qsizetype start = this->pos;
    if(IsBorder(Peek()))
    {
        const bool isDouble = (Peek() == '>' || Peek() == '<') && Peek(1) == Peek();
        this->pos += isDouble ? 2 : 1;
    }
    else
    {
        while(this->pos < this->data.size() && !IsSpace(Peek()) && !IsBorder(Peek()))
        {
            this->pos++;
        }
    }
    QByteArray word = this->data.mid(start, this->pos - start);
    NPdfValue value;
    if(word == "true" || word == "false")
    {
        value = NPdfValue(NPdfKind::TRUTH, word == "true" ? 1 : 0);
    }
    else if(word != "null")
    {
        value = NPdfValue(NPdfKind::WORD, std::move(word));
    }
    return value;
}

}
