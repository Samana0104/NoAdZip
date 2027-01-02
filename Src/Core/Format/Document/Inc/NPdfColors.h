#pragma once

#include "NPdfFunction.h"

namespace NoAdZip
{

// What the numbers of a picture in a PDF file mean
class NPdfColors final
{
public:
    enum class NType : quint8
    {
        GRAY,
        COLOR,
        PRINT, // cyan, magenta, yellow, black
        LAB,
        PALETTE,
        INKS // special inks, with a function that makes normal colors out of them
    };
    using NColor = std::array<quint8, 3>;

    // value: a name or a list. resources: of the page, which can give names to colors
    NPdfColors(const NPdfFile& file, const NPdfValue& value, const NPdfValue& resources, int depth = 0);

    [[nodiscard]] NType GetType() const;
    [[nodiscard]] size_t GetChannels() const;
    // The range of each channel, if the picture does not say it. bits: of a channel
    [[nodiscard]] std::pair<double, double> GetRange(size_t channel, unsigned bits) const;
    [[nodiscard]] NColor Convert(std::span<const double> channels) const;
    // Red, green, and blue for each color of a palette
    [[nodiscard]] const QByteArray& GetPalette() const;

private:
    void Load(const NPdfFile& file, const NPdfValue& list, const NPdfValue& resources, int depth);

    NType type = NType::GRAY;
    size_t channels = 1;
    std::shared_ptr<const NPdfColors> base;
    NPdfFunctionPtr function;
    QByteArray palette;
    std::array<double, 4> labRange{ -100, 100, -100, 100 };
};

}
