#include "NModelText.h"

namespace NoAdZip
{

void NModelText::AddNumber(QByteArray& text, float number)
{
    constexpr size_t MAX_DIGITS = 48;
    std::array<char, MAX_DIGITS> digits{};
    const std::to_chars_result result = std::to_chars(digits.data(), digits.data() + digits.size(), std::isfinite(number) ? number : 0.0F);
    text.append(digits.data(), result.ptr - digits.data());
}

void NModelText::AddNumbers(QByteArray& text, std::span<const float> numbers)
{
    for(size_t index = 0; index < numbers.size(); index++)
    {
        if(index > 0)
        {
            text += ' ';
        }
        AddNumber(text, numbers[index]);
    }
}

QByteArray NModelText::ToText(std::span<const float> numbers)
{
    QByteArray text;
    AddNumbers(text, numbers);
    return text;
}

QByteArray NModelText::Quote(const QString& text)
{
    QByteArray quoted = text.toUtf8();
    quoted.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', ' ');
    return '"' + quoted + '"';
}

std::vector<std::array<float, 2>> NModelText::TurnCoords(std::vector<std::array<float, 2>> coords)
{
    for(std::array<float, 2>& coord : coords)
    {
        coord[1] = 1 - coord[1];
    }
    return coords;
}

std::array<float, 3> NModelText::ToFloats(const std::array<double, 3>& numbers)
{
    return { static_cast<float>(numbers[0]), static_cast<float>(numbers[1]), static_cast<float>(numbers[2]) };
}

}
