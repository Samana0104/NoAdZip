#pragma once

#include "NAacStream.h"

namespace NoAdZip
{

// Guesses the values of a spectrum from the ones of the last two packets (main profile of AAC). One for each channel
class NAacPredictor final
{
public:
    NAacPredictor();

    // Adds what was guessed to the spectrum.
    void Process(NAacStream& stream, size_t rateIndex);

private:
    static constexpr size_t COUNT = 672;

    struct NGuess
    {
        std::array<float, 2> links{};
        std::array<float, 2> sizes{ 1, 1 };
        std::array<float, 2> last{};
    };

    static void Predict(NGuess& guess, float& value, bool isUsed);

    std::array<NGuess, COUNT> guesses;
};

}
