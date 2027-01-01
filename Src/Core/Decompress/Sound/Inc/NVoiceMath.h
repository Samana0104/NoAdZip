#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The voices in Opus are made with whole numbers, and every decoder has to round them in the same way.
class NVoiceMath final
{
public:
    NVoiceMath() = delete;

    // The upper bits of a product, without the lowest 16
    [[nodiscard]] static constexpr qint32 Multiply(qint32 value, qint32 factor)
    {
        constexpr unsigned SHIFT = 16;
        return static_cast<qint32>(qint64{ value } * factor >> SHIFT);
    }

    // Leaves bits out, and rounds.
    [[nodiscard]] static constexpr qint64 Round(qint64 value, unsigned bits)
    {
        return ((value >> (bits - 1)) + 1) >> 1;
    }

    [[nodiscard]] static constexpr qint32 Limit(qint64 value)
    {
        return static_cast<qint32>(std::clamp<qint64>(value, std::numeric_limits<qint32>::min(), std::numeric_limits<qint32>::max()));
    }

    [[nodiscard]] static constexpr qint16 LimitSample(qint64 value)
    {
        return static_cast<qint16>(std::clamp<qint64>(value, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max()));
    }

    // 2 to the power of bits, divided by a number above 0
    [[nodiscard]] static qint32 Invert(qint32 value, int bits);
    // value * 2 to the power of bits, divided by another number above 0. value is above 0 as well.
    [[nodiscard]] static qint32 Divide(qint32 value, qint32 divisor, int bits);

private:
    [[nodiscard]] static qint32 Shift(qint32 value, int right);
};

}
