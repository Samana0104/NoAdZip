#include "NBitPicture.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;

void CheckSize(quint32 width, quint32 height)
{
    constexpr quint64 MAX_POINTS = 512ULL * 1024 * 1024;
    if(quint64{ width } * height > MAX_POINTS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

}

NBitPicture::NBitPicture(quint32 width, quint32 height, quint8 fill)
    : width(width)
    , height(height)
{
    CheckSize(width, height);
    this->points.resize(size_t{ width } * height, fill);
}

NBitPicture::NBitPicture(quint32 width, quint32 height, std::span<const quint8> rows)
    : NBitPicture(width, height)
{
    const size_t rowSize = (size_t{ width } + BYTE_BITS - 1) / BYTE_BITS;
    for(size_t place = 0; place < this->points.size(); place++)
    {
        const size_t x = place % width;
        const size_t byte = place / width * rowSize + x / BYTE_BITS;
        this->points[place] = byte < rows.size() ? rows[byte] >> (BYTE_BITS - 1 - x % BYTE_BITS) & 1 : 0;
    }
}

quint32 NBitPicture::GetWidth() const
{
    return this->width;
}

quint32 NBitPicture::GetHeight() const
{
    return this->height;
}

quint8* NBitPicture::GetRow(quint32 y)
{
    return this->points.data() + size_t{ y } * this->width;
}

const quint8* NBitPicture::GetRow(quint32 y) const
{
    return this->points.data() + size_t{ y } * this->width;
}

void NBitPicture::Draw(const NBitPicture& other, qint64 x, qint64 y, NMix mix)
{
    const qint64 left = std::max<qint64>(0, -x);
    const qint64 right = std::min<qint64>(other.width, this->width - x);
    const qint64 bottom = std::min<qint64>(other.height, this->height - y);
    for(qint64 row = std::max<qint64>(0, -y); row < bottom && left < right; row++)
    {
        const quint8* const from = other.GetRow(static_cast<quint32>(row));
        quint8* const to = GetRow(static_cast<quint32>(y + row)) + x;
        for(qint64 column = left; column < right; column++)
        {
            switch(mix)
            {
            case NMix::OR:
                to[column] |= from[column];
                break;
            case NMix::AND:
                to[column] &= from[column];
                break;
            case NMix::XOR:
                to[column] ^= from[column];
                break;
            case NMix::XNOR:
                to[column] = to[column] == from[column] ? 1 : 0;
                break;
            case NMix::REPLACE:
                to[column] = from[column];
                break;
            }
        }
    }
}

NBitPicture NBitPicture::Cut(qint64 x, qint64 y, quint32 newWidth, quint32 newHeight) const
{
    NBitPicture part(newWidth, newHeight);
    part.Draw(*this, -x, -y, NMix::REPLACE);
    return part;
}

void NBitPicture::Grow(quint32 newHeight, quint8 fill)
{
    CheckSize(this->width, newHeight);
    this->points.resize(size_t{ this->width } * newHeight, fill);
    this->height = newHeight;
}

std::vector<quint8> NBitPicture::Pack() const
{
    const size_t rowSize = (size_t{ this->width } + BYTE_BITS - 1) / BYTE_BITS;
    std::vector<quint8> rows(rowSize * this->height);
    for(size_t place = 0; place < this->points.size(); place++)
    {
        const size_t x = place % this->width;
        rows[place / this->width * rowSize + x / BYTE_BITS] |= static_cast<quint8>(this->points[place] << (BYTE_BITS - 1 - x % BYTE_BITS));
    }
    return rows;
}

}
