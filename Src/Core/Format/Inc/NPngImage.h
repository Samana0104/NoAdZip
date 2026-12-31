#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Pictures that games keep in a form of their own, such as icons, are saved as PNG.
class NPngImage final
{
public:
    NPngImage() = delete;

    static constexpr size_t PIXEL_SIZE = 4;

    // pixels: red, green, blue, and alpha, starting at the top left
    [[nodiscard]] static QByteArray Make(quint32 width, quint32 height, std::span<const quint8> pixels);
};

}
