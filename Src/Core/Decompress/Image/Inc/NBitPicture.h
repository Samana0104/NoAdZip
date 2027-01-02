#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A picture with black and white points. Each point has a byte of its own, which is 1 for black.
class NBitPicture final
{
public:
    enum class NMix : quint8
    {
        OR,
        AND,
        XOR,
        XNOR,
        REPLACE
    };

    NBitPicture() = default;
    // Throws TOO_LARGE.
    NBitPicture(quint32 width, quint32 height, quint8 fill = 0);
    // rows: of whole bytes
    NBitPicture(quint32 width, quint32 height, std::span<const quint8> rows);

    [[nodiscard]] quint32 GetWidth() const;
    [[nodiscard]] quint32 GetHeight() const;
    [[nodiscard]] quint8* GetRow(quint32 y);
    [[nodiscard]] const quint8* GetRow(quint32 y) const;
    // Points outside of the picture are white.
    [[nodiscard]] inline quint8 Get(qint64 x, qint64 y) const
    {
        const bool isInside = x >= 0 && y >= 0 && x < this->width && y < this->height;
        return isInside ? this->points[static_cast<size_t>(y) * this->width + static_cast<size_t>(x)] : 0;
    }

    // Draws another picture on this one.
    void Draw(const NBitPicture& other, qint64 x, qint64 y, NMix mix);
    [[nodiscard]] NBitPicture Cut(qint64 x, qint64 y, quint32 newWidth, quint32 newHeight) const;
    // Makes the picture higher.
    void Grow(quint32 newHeight, quint8 fill);
    [[nodiscard]] std::vector<quint8> Pack() const;

private:
    quint32 width = 0;
    quint32 height = 0;
    std::vector<quint8> points;
};

}
