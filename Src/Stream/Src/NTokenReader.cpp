#include "NTokenReader.h"

#include <QStringDecoder>

#include "NArchiveError.h"

namespace NoAdZip
{

NTokenReader::NTokenReader(QByteArray data, const NRules& rules)
    : data(std::move(data))
    , rules(rules)
{
}

bool NTokenReader::StartsWith(QByteArrayView text) const
{
    return !text.isEmpty() && QByteArrayView(this->data).sliced(this->pos).startsWith(text);
}

void NTokenReader::SkipSpace()
{
    while(this->pos < this->data.size())
    {
        const char letter = this->data.at(this->pos);
        if(static_cast<quint8>(letter) <= ' ' || this->rules.separators.contains(letter))
        {
            this->pos++;
        }
        else if(StartsWith(this->rules.comment))
        {
            static_cast<void>(ReadLine());
        }
        else if(this->rules.hasLongComments && StartsWith("/*"))
        {
            const qsizetype end = this->data.indexOf("*/", this->pos + 2);
            this->pos = end < 0 ? this->data.size() : end + 2;
        }
        else
        {
            break;
        }
    }
}

QByteArrayView NTokenReader::Read()
{
    SkipSpace();
    this->isText = false;
    const QByteArrayView all(this->data);
    qsizetype start = this->pos;
    if(start == all.size())
    {
        return {};
    }
    if(all[start] == '"')
    {
        this->isText = true;
        start++;
        qsizetype end = start;
        while(end < all.size() && all[end] != '"')
        {
            end += all[end] == '\\' ? 2 : 1;
        }
        end = std::min(end, all.size());
        this->pos = std::min(end + 1, all.size());
        return all.sliced(start, end - start);
    }
    if(this->rules.marks.contains(all[start]))
    {
        this->pos++;
        return all.sliced(start, 1);
    }
    while(this->pos < all.size())
    {
        const char letter = all[this->pos];
        if(static_cast<quint8>(letter) <= ' ' || letter == '"' || this->rules.marks.contains(letter) || this->rules.separators.contains(letter) || StartsWith(this->rules.comment))
        {
            break;
        }
        this->pos++;
    }
    return all.sliced(start, this->pos - start);
}

QByteArrayView NTokenReader::Peek()
{
    const qsizetype start = this->pos;
    const bool wasText = this->isText;
    const QByteArrayView word = Read();
    this->pos = start;
    this->isText = wasText;
    return word;
}

bool NTokenReader::IsText() const
{
    return this->isText;
}

bool NTokenReader::IsAtEnd()
{
    SkipSpace();
    return this->pos >= this->data.size();
}

double NTokenReader::ReadNumber()
{
    bool isNumber = false;
    const double number = Read().toDouble(&isNumber);
    if(!isNumber)
    {
        ThrowDamaged();
    }
    return number;
}

quint32 NTokenReader::ReadIndex()
{
    bool isNumber = false;
    const quint32 number = Read().toUInt(&isNumber);
    if(!isNumber)
    {
        ThrowDamaged();
    }
    return number;
}

void NTokenReader::Expect(QByteArrayView wanted)
{
    if(Read() != wanted)
    {
        ThrowDamaged();
    }
}

QByteArrayView NTokenReader::ReadLine()
{
    const QByteArrayView all(this->data);
    const qsizetype start = this->pos;
    while(this->pos < all.size() && all[this->pos] != '\n' && all[this->pos] != '\r')
    {
        this->pos++;
    }
    const QByteArrayView line = all.sliced(start, this->pos - start);
    if(this->pos < all.size() && all[this->pos] == '\r')
    {
        this->pos++;
    }
    if(this->pos < all.size() && all[this->pos] == '\n')
    {
        this->pos++;
    }
    return line;
}

void NTokenReader::Skip(quint64 size)
{
    if(size > static_cast<quint64>(this->data.size() - this->pos))
    {
        ThrowDamaged();
    }
    this->pos += static_cast<qsizetype>(size);
}

void NTokenReader::Rewind(qsizetype start)
{
    this->pos = start;
}

void NTokenReader::SkipBlock(char open, char close)
{
    qsizetype depth = 1;
    while(depth > 0 && !IsAtEnd())
    {
        const QByteArrayView word = Read();
        if(!this->isText && word.size() == 1)
        {
            depth += word.front() == open ? 1 : 0;
            depth -= word.front() == close ? 1 : 0;
        }
    }
}

qsizetype NTokenReader::GetPos() const
{
    return this->pos;
}

QByteArrayView NTokenReader::GetPart(qsizetype start, qsizetype end) const
{
    const QByteArrayView part = QByteArrayView(this->data).sliced(start, end - start);
    return part;
}

QByteArray NTokenReader::ToUtf8(const QByteArray& data)
{
    QByteArray text = data;
    if(data.startsWith("\xFF\xFE") || data.startsWith("\xFE\xFF"))
    {
        const QString decoded = QStringDecoder(QStringDecoder::Utf16)(data);
        text = decoded.toUtf8();
    }
    else if(data.startsWith("\xEF\xBB\xBF"))
    {
        text = data.sliced(3);
    }
    return text;
}

}
