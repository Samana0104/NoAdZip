#pragma once

#include <QByteArray>

namespace NoAdZip
{

struct NPixels
{
    quint32 width = 0;
    quint32 height = 0;
    std::vector<quint8> data; // red, green, blue, and alpha, starting at the top left
};

// A picture whose rows are packed like in a PNG file: whole bytes, with the first pixel in the highest bits
struct NPngRows
{
    enum class NColor : quint8
    {
        GRAY = 0,
        COLOR = 2,
        PALETTE = 3
    };

    quint32 width = 0;
    quint32 height = 0;
    unsigned depth = 8; // bits of a channel
    NColor color = NColor::GRAY;
    QByteArray palette; // red, green, and blue for each color
    std::span<const quint8> rows;

    [[nodiscard]] size_t GetRowSize() const;
};

// Pictures that games keep in a form of their own, such as icons, are saved as PNG.
class NPngImage final
{
public:
    NPngImage() = delete;

    static constexpr size_t PIXEL_SIZE = 4;

    // pixels: red, green, blue, and alpha, starting at the top left
    [[nodiscard]] static QByteArray Make(quint32 width, quint32 height, std::span<const quint8> pixels);
    // Keeps the rows as they are, so that pictures with few colors stay small.
    [[nodiscard]] static QByteArray Make(const NPngRows& picture);
    // Returns nothing if it is another kind of file. Throws DAMAGED or TOO_LARGE.
    [[nodiscard]] static std::optional<NPixels> Read(const QByteArray& png, quint64 maxPixels = std::numeric_limits<quint64>::max());
};

}
