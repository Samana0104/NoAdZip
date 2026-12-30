#pragma once

#include "NAceMode.h"

namespace NoAdZip
{

// The picture mode of ACE 2: each pixel is guessed from its neighbours, and the data holds the differences.
class NAcePicture final
{
public:
    // Reads the size of a row.
    explicit NAcePicture(NMsbBitReader& reader);

    // Appends the next row. Returns the next mode if there are no more rows.
    [[nodiscard]] std::optional<NAceMode> DecodeRow(NMsbBitReader& reader, std::vector<quint8>& out);

private:
    static constexpr size_t PREDICTORS = 4;
    static constexpr size_t CONTEXTS = 365;

    // What was learned about pixels with neighbours of the same kind
    struct NContext
    {
        int useCount = 0;
        int errorSum = 4;
        size_t predictor = 0;
        std::array<int, PREDICTORS> costs{};
    };
    using NModel = std::array<NContext, CONTEXTS>;

    // The neighbours of the current pixel: upper left, above, upper right, and left
    struct NPixels
    {
        int corner = 0;
        int above = 0;
        int next = 0;
        int left = 0;

        [[nodiscard]] size_t GetContext() const;
        [[nodiscard]] int Guess(size_t predictor) const;
    };

    [[nodiscard]] static quint32 ReadNumber(NMsbBitReader& reader, unsigned lowBits);
    [[nodiscard]] static int DecodePixel(NMsbBitReader& reader, NContext& context, const NPixels& pixels);

    size_t width = 0;
    size_t planes = 0;
    std::vector<quint8> previous; // with some zeros at both ends
    std::vector<quint8> current;
    NModel firstModel{};
    NModel otherModel{};
};

}
