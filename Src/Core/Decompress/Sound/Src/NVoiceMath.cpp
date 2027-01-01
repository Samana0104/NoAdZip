#include "NVoiceMath.h"

namespace NoAdZip
{

namespace
{

constexpr int WORD = 16;

// Moves the highest bit of a number above 0 right below the sign.
[[nodiscard]] int CountFree(qint32 value)
{
    return std::countl_zero(static_cast<quint32>(value)) - 1;
}

// A first guess of the inverse
[[nodiscard]] qint32 Guess(qint32 value)
{
    constexpr qint32 ONE = std::numeric_limits<qint32>::max() >> 2;
    return ONE / (value >> WORD);
}

}

qint32 NVoiceMath::Shift(qint32 value, int right)
{
    constexpr int SIZE = 32;
    const qint64 wide = value;
    return right < 0 ? Limit(wide * (qint64{ 1 } << std::min(-right, SIZE - 1))) : right < SIZE ? value >> right
                                                                                                : 0;
}

qint32 NVoiceMath::Invert(qint32 value, int bits)
{
    constexpr qint64 ONE = qint64{ 1 } << 29;
    constexpr int RESULT_BITS = 61;
    const int free = CountFree(value);
    const qint32 full = value << free;
    const qint32 guess = Guess(full);
    const qint32 error = static_cast<qint32>((ONE - Multiply(full, guess)) * 8);
    const qint32 result = static_cast<qint32>((qint64{ guess } << WORD) + Multiply(error, guess));
    const qint32 shifted = Shift(result, RESULT_BITS - free - bits);
    return shifted;
}

qint32 NVoiceMath::Divide(qint32 value, qint32 divisor, int bits)
{
    constexpr int SIZE = 32;
    constexpr int RESULT_BITS = 29;
    const int free = CountFree(value);
    const int divisorFree = CountFree(divisor);
    const qint32 full = value << free;
    const qint32 fullDivisor = divisor << divisorFree;
    const qint32 guess = Guess(fullDivisor);
    const qint32 first = Multiply(full, guess);
    const qint32 rest = static_cast<qint32>(full - (qint64{ fullDivisor } * first >> SIZE) * 8);
    const qint32 result = static_cast<qint32>(qint64{ first } + Multiply(rest, guess));
    const qint32 shifted = Shift(result, RESULT_BITS + free - divisorFree - bits);
    return shifted;
}

}
