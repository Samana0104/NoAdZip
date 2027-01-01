#include "NTextScanner.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_WORD_SIZE = 1024 * 1024; // longer ones are not text

[[nodiscard]] bool IsSpace(char letter)
{
    return letter == ' ' || (letter >= '\t' && letter <= '\r') || letter == '\0';
}

}

NTextScanner::NTextScanner(NFileReaderPtr file, quint64 start)
    : file(std::move(file))
    , bufferStart(start)
{
}

std::optional<char> NTextScanner::Peek()
{
    if(this->pos >= this->buffer.size())
    {
        constexpr size_t BUFFER_SIZE = 64 * 1024;
        this->bufferStart += static_cast<quint64>(this->buffer.size());
        this->pos = 0;
        this->buffer = this->file->Peek(this->bufferStart, BUFFER_SIZE);
    }
    return this->buffer.isEmpty() ? std::nullopt : std::optional<char>(this->buffer[this->pos]);
}

QByteArrayView NTextScanner::TakeWord()
{
    this->word.resize(0);
    std::optional<char> letter = Peek();
    while(letter.has_value() && IsSpace(*letter))
    {
        this->pos++;
        letter = Peek();
    }
    while(letter.has_value() && !IsSpace(*letter))
    {
        if(this->word.size() >= MAX_WORD_SIZE)
        {
            ThrowDamaged();
        }
        this->word.append(*letter);
        this->pos++;
        letter = Peek();
    }
    return this->word;
}

QByteArray NTextScanner::ReadWord()
{
    const QByteArray taken = TakeWord().toByteArray();
    return taken;
}

QByteArray NTextScanner::ReadLine()
{
    QByteArray line;
    std::optional<char> letter = Peek();
    while(letter.has_value() && *letter != '\n' && *letter != '\r')
    {
        if(line.size() >= MAX_WORD_SIZE)
        {
            ThrowDamaged();
        }
        line.append(*letter);
        this->pos++;
        letter = Peek();
    }
    if(letter == '\r')
    {
        this->pos++;
        letter = Peek();
    }
    if(letter == '\n')
    {
        this->pos++;
    }
    return line;
}

double NTextScanner::ReadNumber()
{
    bool isNumber = false;
    const double number = TakeWord().toDouble(&isNumber);
    if(!isNumber)
    {
        ThrowDamaged();
    }
    return number;
}

quint32 NTextScanner::ReadIndex()
{
    bool isNumber = false;
    const quint32 number = TakeWord().toUInt(&isNumber);
    if(!isNumber)
    {
        ThrowDamaged();
    }
    return number;
}

quint64 NTextScanner::GetPos() const
{
    return this->bufferStart + static_cast<quint64>(this->pos);
}

bool NTextScanner::IsAtEnd()
{
    return !Peek().has_value();
}

}
