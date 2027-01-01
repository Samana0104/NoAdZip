#pragma once

#include <QByteArray>

namespace NoAdZip
{

// A new key for signatures on the curve P-256 (FIPS 186-4)
class NEcdsaKey final
{
public:
    NEcdsaKey();

    // The public half, in the form that certificates use (DER)
    [[nodiscard]] QByteArray GetPublicKey() const;
    // hash: of SHA-256. The result is always different, and always has this size.
    [[nodiscard]] QByteArray Sign(const QByteArray& hash) const;
    static constexpr qsizetype SIGNATURE_SIZE = 71;

private:
    static constexpr size_t WORD_COUNT = 8;
    using NNumber = std::array<quint32, WORD_COUNT>; // the lowest word first

    // A point as x / z^2 and y / z^3, which needs no divisions. z is 0 for the point that is nowhere.
    struct NPoint
    {
        NNumber x{};
        NNumber y{};
        NNumber z{};
    };
    // Numbers below a prime
    class NField final
    {
    public:
        explicit NField(const NNumber& modulus);

        [[nodiscard]] NNumber Add(const NNumber& first, const NNumber& second) const;
        [[nodiscard]] NNumber Subtract(const NNumber& first, const NNumber& second) const;
        [[nodiscard]] NNumber Multiply(const NNumber& first, const NNumber& second) const;
        [[nodiscard]] NNumber Invert(const NNumber& number) const;
        // For numbers that are less than twice the prime
        [[nodiscard]] NNumber Reduce(const NNumber& number) const;

    private:
        NNumber modulus;
    };

    [[nodiscard]] static NNumber FromBytes(const QByteArray& bytes); // the highest byte first
    [[nodiscard]] static QByteArray ToBytes(const NNumber& number);
    [[nodiscard]] static bool IsZero(const NNumber& number);
    [[nodiscard]] static bool IsLess(const NNumber& first, const NNumber& second);
    // From 1 up to the number of points
    [[nodiscard]] static NNumber MakeSecret();
    [[nodiscard]] static NPoint Double(const NPoint& point);
    [[nodiscard]] static NPoint Add(const NPoint& first, const NPoint& second);
    // Goes from the base point as many steps as factor says. The result has z = 1.
    [[nodiscard]] static NPoint MultiplyBase(const NNumber& factor);
    [[nodiscard]] static QByteArray MakeInteger(const NNumber& number);

    NNumber secret;
    NPoint open;
};

}
