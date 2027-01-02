#include "NUuDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_LINE_SIZE = 4096;
constexpr quint8 NO_VALUE = 0xFF;

// The value of each letter with 6 bits
constexpr std::array<quint8, 256> MakeValues(const bool isXx)
{
    constexpr QByteArrayView LETTERS{ "+-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" };
    constexpr quint8 FIRST = 0x20;
    constexpr quint8 LAST = 0x60;
    std::array<quint8, 256> values{};
    values.fill(NO_VALUE);
    for(quint8 index = 0; isXx && index < LETTERS.size(); index++)
    {
        values[static_cast<quint8>(LETTERS[index])] = index;
    }
    for(quint8 letter = FIRST; !isXx && letter <= LAST; letter++)
    {
        values[letter] = (letter - FIRST) & 0x3F;
    }
    return values;
}

constexpr std::array<quint8, 256> UU_VALUES = MakeValues(false);
constexpr std::array<quint8, 256> XX_VALUES = MakeValues(true);

QByteArray DecodeYenc(const QByteArray& line)
{
    constexpr quint8 SHIFT = 42;
    constexpr quint8 ESCAPE_SHIFT = 64;
    QByteArray data;
    data.reserve(line.size());
    for(qsizetype index = 0; index < line.size(); index++)
    {
        const bool isEscape = line[index] == '=' && index + 1 < line.size();
        index += isEscape ? 1 : 0;
        data += static_cast<char>(static_cast<quint8>(line[index]) - SHIFT - (isEscape ? ESCAPE_SHIFT : 0));
    }
    return data;
}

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
    if(kind == NUuKind::YENC)
    {
        const QByteArray decoded = DecodeYenc(line);
        return decoded;
    }

    // The first character is the number of bytes. Then four characters stand for three bytes, with 6 bits in each.
    const std::array<quint8, 256>& values = kind == NUuKind::XX ? XX_VALUES : UU_VALUES;
    if(line.isEmpty())
    {
        return std::nullopt;
    }
    const auto getValue = [&line, &values](qsizetype index) -> quint32
    {
        // Spaces at the end of a line got lost in some mail programs.
        const quint32 value = index < line.size() ? values[static_cast<quint8>(line.at(index))] : 0;
        return value;
    };
    const bool isValid = std::ranges::all_of(line, [&values](char character)
                                             {
                                                 return values[static_cast<quint8>(character)] != NO_VALUE;
                                             });
    if(!isValid)
    {
        return std::nullopt;
    }
    const qsizetype size = getValue(0);
    const qsizetype groupCount = (size + 2) / 3;
    if(line.size() > 1 + groupCount * 4 + 2) // some programs add a checksum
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
    const bool isEnd = kind == NUuKind::BASE64 ? line == "====" : kind == NUuKind::YENC ? line.startsWith("=yend ")
                                                                                        : line == "end";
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
        if(this->kind == NUuKind::YENC && this->input->IsAtEnd())
        {
            break;
        }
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
