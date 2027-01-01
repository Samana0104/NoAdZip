#include "NAacPredictor.h"

namespace NoAdZip
{

namespace
{

// All decoders have to round in the same way. Only the upper half of each number counts.
constexpr quint32 UPPER_HALF = 0xFFFF0000;

[[nodiscard]] float Cut(float value)
{
    const float cut = std::bit_cast<float>(std::bit_cast<quint32>(value) & UPPER_HALF);
    return cut;
}

[[nodiscard]] float Round(float value)
{
    constexpr quint32 HALF = 0x8000;
    const float rounded = std::bit_cast<float>((std::bit_cast<quint32>(value) + HALF) & UPPER_HALF);
    return rounded;
}

[[nodiscard]] float RoundToEven(float value)
{
    constexpr quint32 ALMOST_HALF = 0x7FFF;
    const quint32 bits = std::bit_cast<quint32>(value);
    const float rounded = std::bit_cast<float>((bits + ALMOST_HALF + (bits >> 16 & 1)) & UPPER_HALF);
    return rounded;
}

}

NAacPredictor::NAacPredictor() = default;

void NAacPredictor::Predict(NGuess& guess, float& value, bool isUsed)
{
    constexpr float FADE = 61.0F / 64;
    constexpr float MEMORY = 29.0F / 32;
    const float first = guess.sizes[0] > 1 ? guess.links[0] * RoundToEven(FADE / guess.sizes[0]) : 0;
    const float second = guess.sizes[1] > 1 ? guess.links[1] * RoundToEven(FADE / guess.sizes[1]) : 0;
    const float guessed = Round(first * guess.last[0] + second * guess.last[1]);
    value += isUsed ? guessed : 0;
    const float error = value;
    const float rest = error - first * guess.last[0];
    guess.links[1] = Cut(MEMORY * guess.links[1] + guess.last[1] * rest);
    guess.sizes[1] = Cut(MEMORY * guess.sizes[1] + 0.5F * (guess.last[1] * guess.last[1] + rest * rest));
    guess.links[0] = Cut(MEMORY * guess.links[0] + guess.last[0] * error);
    guess.sizes[0] = Cut(MEMORY * guess.sizes[0] + 0.5F * (guess.last[0] * guess.last[0] + error * error));
    guess.last[1] = Cut(FADE * (guess.last[0] - first * error));
    guess.last[0] = Cut(FADE * error);
}

void NAacPredictor::Process(NAacStream& stream, size_t rateIndex)
{
    const NAacLayout& layout = stream.layout;
    if(layout.IsShort())
    {
        this->guesses.fill({});
        return;
    }
    const std::span<const quint16> bands = NAacTables::GetBands(rateIndex, false);
    for(size_t band = 0; band < NAacTables::GetPredictedBands(rateIndex); band++)
    {
        const bool isUsed = band < layout.predicted.size() && layout.predicted[band];
        for(size_t index = bands[band]; index < std::min<size_t>(bands[band + 1], COUNT); index++)
        {
            Predict(this->guesses[index], stream.values[index], isUsed);
        }
    }
    if(layout.resetGroup > 0)
    {
        constexpr size_t GROUP_COUNT = 30;
        for(size_t index = layout.resetGroup - size_t{ 1 }; index < COUNT; index += GROUP_COUNT)
        {
            this->guesses[index] = {};
        }
    }
}

}
