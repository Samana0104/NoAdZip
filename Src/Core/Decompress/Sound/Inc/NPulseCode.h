#pragma once

#include "NOpusCoder.h"

namespace NoAdZip
{

// A list of whole numbers whose sizes add up to a known sum. Opus stores the shape of a spectrum with it: as many pulses as the sum
// says lie on the places of the list. All lists with the same sum are counted, and the file has the number of one of them.
class NPulseCode final
{
public:
    static constexpr size_t MAX_SIZE = 176; // numbers in a list
    static constexpr int MAX_CHOICE = 40;

    NPulseCode() = delete;

    // pulses: the list. sum: of the sizes, above 0. Returns the sum of the squares.
    static float Code(NOpusCoder& coder, std::span<int> pulses, int sum);

    // Only some sums are allowed. Returns the number of the one that fits best into a budget, in parts of a bit.
    [[nodiscard]] static int FindChoice(size_t size, int budget);
    [[nodiscard]] static int GetSum(int choice);
    // What a list with this sum needs, in parts of a bit
    [[nodiscard]] static int GetBits(size_t size, int choice);
    // The same for the largest sum that fits into one code
    [[nodiscard]] static int GetMostBits(size_t size);
};

}
