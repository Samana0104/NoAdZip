#pragma once

#include <QHash>

namespace NoAdZip
{

// The few colors of an old picture, whose pixels are numbers in this list
class NColorTable final
{
public:
    using NColor = std::array<quint8, 3>;

    explicit NColorTable(std::vector<NColor> colors);
    // Finds the colors that fit best. pixels: red, green, blue, and alpha
    [[nodiscard]] static NColorTable Choose(std::span<const quint8> pixels, size_t maxCount);

    [[nodiscard]] const std::vector<NColor>& GetColors() const;
    // The number of the nearest color
    [[nodiscard]] quint8 Find(const NColor& color);

private:
    std::vector<NColor> colors;
    QHash<quint32, quint8> known;
};

}
