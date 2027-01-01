#pragma once

#include <QString>

namespace NoAdZip
{

// Texts of 3D models consist mostly of numbers.
class NModelText final
{
public:
    // Always with a dot, and with as many digits as are needed to get the same number again
    static void AddNumber(QByteArray& text, float number);
    // With a space between them
    static void AddNumbers(QByteArray& text, std::span<const float> numbers);
    [[nodiscard]] static QByteArray ToText(std::span<const float> numbers);
    // Vectors one after another, with a text between them
    template <size_t SIZE>
    [[nodiscard]] static QByteArray ToList(const std::vector<std::array<float, SIZE>>& vectors, QByteArrayView separator, QByteArrayView open = {}, QByteArrayView close = {}, QByteArrayView comma = " ")
    {
        QByteArray text;
        for(size_t index = 0; index < vectors.size(); index++)
        {
            text += index > 0 ? separator : QByteArrayView();
            text += open;
            for(size_t axis = 0; axis < SIZE; axis++)
            {
                text += axis > 0 ? comma : QByteArrayView();
                AddNumber(text, vectors[index][axis]);
            }
            text += close;
        }
        return text;
    }
    // Quotes, and a mark in front of quotes inside
    [[nodiscard]] static QByteArray Quote(const QString& text);
    // The places in a picture, counted from the top left
    [[nodiscard]] static std::vector<std::array<float, 2>> TurnCoords(std::vector<std::array<float, 2>> coords);
    [[nodiscard]] static std::array<float, 3> ToFloats(const std::array<double, 3>& numbers);

    NModelText() = delete;
};

}
