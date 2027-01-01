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

// Pictures that games keep in a form of their own, such as icons, are saved as PNG.
class NPngImage final
{
public:
    NPngImage() = delete;

    static constexpr size_t PIXEL_SIZE = 4;

    // pixels: red, green, blue, and alpha, starting at the top left
    [[nodiscard]] static QByteArray Make(quint32 width, quint32 height, std::span<const quint8> pixels);
    // Returns nothing if it is another kind of file. Throws DAMAGED or TOO_LARGE.
    [[nodiscard]] static std::optional<NPixels> Read(const QByteArray& png, quint64 maxPixels = std::numeric_limits<quint64>::max());
};

}
