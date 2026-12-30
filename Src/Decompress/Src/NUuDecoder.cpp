#include "NUuDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_LINE_SIZE = 4096;

}

NUuDecoder::NUuDecoder(NInputPtr input, NUuKind kind)
    : input(std::move(input))
    , kind(kind)
{
}

std::optional<QByteArray> NUuDecoder::DecodeLine(const QByteArray& line, NUuKind kind)
{
    if(kind == NUuKind::BASE64)
    {
        const QByteArray::FromBase64Result result = QByteArray::fromBase64Encoding(line, QByteArray::AbortOnBase64DecodingErrors);
        return result ? std::optional(result.decoded) : std::nullopt;
    }

    // The first character is the number of bytes. Then four characters stand for three bytes, with 6 bits in each.
    constexpr quint8 FIRST = 0x20;
    constexpr quint8 LAST = 0x60;
    if(line.isEmpty())
    {
        return std::nullopt;
    }
    const auto getValue = [&line](qsizetype index) -> quint32
    {
        // Spaces at the end of a line got lost in some mail programs.
        const quint8 character = index < line.size() ? static_cast<quint8>(line.at(index)) : FIRST;
        return (character - FIRST) & 0x3F;
    };
    const bool isValid = std::ranges::all_of(line, [](char character)
                                             {
                                                 return static_cast<quint8>(character) >= FIRST && static_cast<quint8>(character) <= LAST;
                                             });
    const qsizetype size = getValue(0);
    const qsizetype groupCount = (size + 2) / 3;
    if(!isValid || line.size() > 1 + groupCount * 4 + 2) // some programs add a checksum
    {
        return std::nullopt;
    }
    QByteArray data;
    data.reserve(groupCount * 3);
    for(qsizetype index = 1; index < 1 + groupCount * 4; index += 4)
    {
        const quint32 bits = (getValue(index) << 18) | (getValue(index + 1) << 12) | (getValue(index + 2) << 6) | getValue(index + 3);
        data.append(static_cast<char>(bits >> 16));
        data.append(static_cast<char>(bits >> 8));
        data.append(static_cast<char>(bits));
    }
    data.truncate(size);
    return data;
}

bool NUuDecoder::IsEnd(const QByteArray& line, NUuKind kind)
{
    const bool isEnd = kind == NUuKind::BASE64 ? line == "====" : line == "end";
    return isEnd;
}

QByteArray NUuDecoder::ReadLine()
{
    QByteArray line;
    while(true)
    {
        if(this->input->IsAtEnd() || line.size() > MAX_LINE_SIZE)
        {
            ThrowDamaged(); // there has to be an end mark
        }
        const char character = static_cast<char>(this->input->ReadU8());
        if(character == '\n')
        {
            break;
        }
        line += character;
    }
    if(line.endsWith('\r'))
    {
        line.chop(1);
    }
    return line;
}

size_t NUuDecoder::Read(quint8* out, size_t size)
{
    while(this->readPos == this->data.size() && !this->isFinished)
    {
        const QByteArray line = ReadLine();
        this->isFinished = IsEnd(line, this->kind);
        if(!this->isFinished)
        {
            const std::optional<QByteArray> decoded = DecodeLine(line, this->kind);
            if(!decoded)
            {
                ThrowDamaged();
            }
            this->data = *decoded;
            this->readPos = 0;
        }
    }
    const size_t count = std::min(size, static_cast<size_t>(this->data.size() - this->readPos));
    std::memcpy(out, this->data.constData() + this->readPos, count);
    this->readPos += static_cast<qsizetype>(count);
    return count;
}

}
