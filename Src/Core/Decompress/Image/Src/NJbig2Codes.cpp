#include "NJbig2Codes.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr quint8 WIDE_BITS = 32;

}

NJbig2Bits::NJbig2Bits(std::span<const quint8> data)
    : data(data)
{
}

quint32 NJbig2Bits::Read(unsigned size)
{
    if(size > this->data.size() * BYTE_BITS - this->bitPos)
    {
        ThrowDamaged();
    }
    quint32 value = 0;
    for(unsigned bit = 0; bit < size; bit++)
    {
        value = value << 1 | (this->data[this->bitPos / BYTE_BITS] >> (BYTE_BITS - 1 - this->bitPos % BYTE_BITS) & 1);
        this->bitPos++;
    }
    return value;
}

void NJbig2Bits::Align()
{
    this->bitPos = (this->bitPos + BYTE_BITS - 1) / BYTE_BITS * BYTE_BITS;
}

void NJbig2Bits::Skip(size_t size)
{
    if(size > this->data.size() - std::min(this->data.size(), this->bitPos / BYTE_BITS))
    {
        ThrowDamaged();
    }
    this->bitPos += size * BYTE_BITS;
}

std::span<const quint8> NJbig2Bits::GetRest() const
{
    return this->data.subspan(this->bitPos / BYTE_BITS);
}

NJbig2Codes::NJbig2Codes(std::vector<NLine> lines)
    : lines(std::move(lines))
{
    unsigned longest = 0;
    for(const NLine& line : this->lines)
    {
        longest = std::max<unsigned>(longest, line.codeBits);
    }
    if(longest > WIDE_BITS)
    {
        ThrowDamaged();
    }
    this->codes.resize(longest + 1);
    quint64 code = 0;
    for(unsigned size = 1; size <= longest; size++)
    {
        code <<= 1;
        for(size_t index = 0; index < this->lines.size(); index++)
        {
            if(this->lines[index].codeBits == size)
            {
                if(code >> size != 0)
                {
                    ThrowDamaged();
                }
                this->codes[size].push_back({ static_cast<quint32>(code), index });
                code++;
            }
        }
    }
}

const NJbig2Codes& NJbig2Codes::GetStandard(size_t number)
{
    static const std::vector<NJbig2Codes> TABLES = []
    {
        const std::vector<std::vector<NLine>> lists{
            { { 0, 1, 4 }, { 16, 2, 8 }, { 272, 3, 16 }, { 65808, 3, 32 } },
            { { 0, 1, 0 }, { 1, 2, 0 }, { 2, 3, 0 }, { 3, 4, 3 }, { 11, 5, 6 }, { 75, 6, 32 }, { 0, 6, 0, NLine::NKind::END } },
            { { -256, 8, 8 }, { 0, 1, 0 }, { 1, 2, 0 }, { 2, 3, 0 }, { 3, 4, 3 }, { 11, 5, 6 }, { -257, 8, 32, NLine::NKind::BELOW }, { 75, 7, 32 }, { 0, 6, 0, NLine::NKind::END } },
            { { 1, 1, 0 }, { 2, 2, 0 }, { 3, 3, 0 }, { 4, 4, 3 }, { 12, 5, 6 }, { 76, 5, 32 } },
            { { -255, 7, 8 }, { 1, 1, 0 }, { 2, 2, 0 }, { 3, 3, 0 }, { 4, 4, 3 }, { 12, 5, 6 }, { -256, 7, 32, NLine::NKind::BELOW }, { 76, 6, 32 } },
            { { -2048, 5, 10 }, { -1024, 4, 9 }, { -512, 4, 8 }, { -256, 4, 7 }, { -128, 5, 6 }, { -64, 5, 5 }, { -32, 4, 5 }, { 0, 2, 7 }, { 128, 3, 7 }, { 256, 3, 8 }, { 512, 4, 9 }, { 1024, 4, 10 }, { -2049, 6, 32, NLine::NKind::BELOW }, { 2048, 6, 32 } },
            { { -1024, 4, 9 }, { -512, 3, 8 }, { -256, 4, 7 }, { -128, 5, 6 }, { -64, 5, 5 }, { -32, 4, 5 }, { 0, 4, 5 }, { 32, 5, 5 }, { 64, 5, 6 }, { 128, 4, 7 }, { 256, 3, 8 }, { 512, 3, 9 }, { 1024, 3, 10 }, { -1025, 5, 32, NLine::NKind::BELOW }, { 2048, 5, 32 } },
            { { -15, 8, 3 }, { -7, 9, 1 }, { -5, 8, 1 }, { -3, 9, 0 }, { -2, 7, 0 }, { -1, 4, 0 }, { 0, 2, 1 }, { 2, 5, 0 }, { 3, 6, 0 }, { 4, 3, 4 }, { 20, 6, 1 }, { 22, 4, 4 }, { 38, 4, 5 }, { 70, 5, 6 }, { 134, 5, 7 }, { 262, 6, 7 }, { 390, 7, 8 }, { 646, 6, 10 }, { -16, 9, 32, NLine::NKind::BELOW }, { 1670, 9, 32 }, { 0, 2, 0, NLine::NKind::END } },
            { { -31, 8, 4 }, { -15, 9, 2 }, { -11, 8, 2 }, { -7, 9, 1 }, { -5, 7, 1 }, { -3, 4, 1 }, { -1, 3, 1 }, { 1, 3, 1 }, { 3, 5, 1 }, { 5, 6, 1 }, { 7, 3, 5 }, { 39, 6, 2 }, { 43, 4, 5 }, { 75, 4, 6 }, { 139, 5, 7 }, { 267, 5, 8 }, { 523, 6, 8 }, { 779, 7, 9 }, { 1291, 6, 11 }, { -32, 9, 32, NLine::NKind::BELOW }, { 3339, 9, 32 }, { 0, 2, 0, NLine::NKind::END } },
            { { -21, 7, 4 }, { -5, 8, 0 }, { -4, 7, 0 }, { -3, 5, 0 }, { -2, 2, 2 }, { 2, 5, 0 }, { 3, 6, 0 }, { 4, 7, 0 }, { 5, 8, 0 }, { 6, 2, 6 }, { 70, 5, 5 }, { 102, 6, 5 }, { 134, 6, 6 }, { 198, 6, 7 }, { 326, 6, 8 }, { 582, 6, 9 }, { 1094, 6, 10 }, { 2118, 7, 11 }, { -22, 8, 32, NLine::NKind::BELOW }, { 4166, 8, 32 }, { 0, 2, 0, NLine::NKind::END } },
            { { 1, 1, 0 }, { 2, 2, 1 }, { 4, 4, 0 }, { 5, 4, 1 }, { 7, 5, 1 }, { 9, 5, 2 }, { 13, 6, 2 }, { 17, 7, 2 }, { 21, 7, 3 }, { 29, 7, 4 }, { 45, 7, 5 }, { 77, 7, 6 }, { 141, 7, 32 } },
            { { 1, 1, 0 }, { 2, 2, 0 }, { 3, 3, 1 }, { 5, 5, 0 }, { 6, 5, 1 }, { 8, 6, 1 }, { 10, 7, 0 }, { 11, 7, 1 }, { 13, 7, 2 }, { 17, 7, 3 }, { 25, 7, 4 }, { 41, 8, 5 }, { 73, 8, 32 } },
            { { 1, 1, 0 }, { 2, 3, 0 }, { 3, 4, 0 }, { 4, 5, 0 }, { 5, 4, 1 }, { 7, 3, 3 }, { 15, 6, 1 }, { 17, 6, 2 }, { 21, 6, 3 }, { 29, 6, 4 }, { 45, 6, 5 }, { 77, 7, 6 }, { 141, 7, 32 } },
            { { -2, 3, 0 }, { -1, 3, 0 }, { 0, 1, 0 }, { 1, 3, 0 }, { 2, 3, 0 } },
            { { -24, 7, 4 }, { -8, 6, 2 }, { -4, 5, 1 }, { -2, 4, 0 }, { -1, 3, 0 }, { 0, 1, 0 }, { 1, 3, 0 }, { 2, 4, 0 }, { 3, 5, 1 }, { 5, 6, 2 }, { 9, 7, 4 }, { -25, 7, 32, NLine::NKind::BELOW }, { 25, 7, 32 } }
        };
        std::vector<NJbig2Codes> tables;
        for(const std::vector<NLine>& list : lists)
        {
            tables.emplace_back(list);
        }
        return tables;
    }();
    return TABLES.at(number - 1);
}

NJbig2Codes NJbig2Codes::Read(std::span<const quint8> data)
{
    constexpr size_t MAX_LINES = 65536;
    NJbig2Bits bits(data);
    const quint32 flags = bits.Read(BYTE_BITS);
    const bool hasEnd = (flags & 1) != 0;
    const unsigned codeSize = (flags >> 1 & 7) + 1;
    const unsigned rangeSize = (flags >> 4 & 7) + 1;
    const qint64 lowest = static_cast<qint32>(bits.Read(WIDE_BITS));
    const qint64 highest = static_cast<qint32>(bits.Read(WIDE_BITS));
    std::vector<NLine> lines;
    qint64 first = lowest;
    while(first < highest && lines.size() < MAX_LINES)
    {
        const quint8 codeBits = static_cast<quint8>(bits.Read(codeSize));
        const quint8 rangeBits = static_cast<quint8>(bits.Read(rangeSize));
        if(rangeBits > WIDE_BITS)
        {
            ThrowDamaged();
        }
        lines.push_back({ first, codeBits, rangeBits });
        first += qint64{ 1 } << rangeBits;
    }
    lines.push_back({ lowest - 1, static_cast<quint8>(bits.Read(codeSize)), WIDE_BITS, NLine::NKind::BELOW });
    lines.push_back({ first, static_cast<quint8>(bits.Read(codeSize)), WIDE_BITS });
    if(hasEnd)
    {
        lines.push_back({ 0, static_cast<quint8>(bits.Read(codeSize)), 0, NLine::NKind::END });
    }
    NJbig2Codes table(std::move(lines));
    return table;
}

std::optional<qint64> NJbig2Codes::Decode(NJbig2Bits& bits) const
{
    quint32 code = 0;
    for(size_t size = 1; size < this->codes.size(); size++)
    {
        code = code << 1 | bits.Read(1);
        const std::vector<NCode>& list = this->codes[size];
        // The codes of one size follow each other.
        if(!list.empty() && code >= list.front().code && code - list.front().code < list.size())
        {
            const NLine& line = this->lines[list[code - list.front().code].line];
            const qint64 extra = bits.Read(line.rangeBits);
            return line.kind == NLine::NKind::END ? std::nullopt : std::optional(line.kind == NLine::NKind::BELOW ? line.first - extra : line.first + extra);
        }
    }
    ThrowDamaged();
}

}
