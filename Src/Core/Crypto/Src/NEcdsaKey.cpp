#include "NEcdsaKey.h"

#include <QRandomGenerator>
#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr int WORD_BITS = 32;

// The numbers of the curve, with the lowest word first
constexpr std::array<quint32, 8> PRIME{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0x00000000, 0x00000000, 0x00000001, 0xFFFFFFFF };
constexpr std::array<quint32, 8> ORDER{ 0xFC632551, 0xF3B9CAC2, 0xA7179E84, 0xBCE6FAAD, 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF };
constexpr std::array<quint32, 8> BASE_X{ 0xD898C296, 0xF4A13945, 0x2DEB33A0, 0x77037D81, 0x63A440F2, 0xF8BCE6E5, 0xE12C4247, 0x6B17D1F2 };
constexpr std::array<quint32, 8> BASE_Y{ 0x37BF51F5, 0xCBB64068, 0x6B315ECE, 0x2BCE3357, 0x7C0F9E16, 0x8EE7EB4A, 0xFE1A7F9B, 0x4FE342E2 };
constexpr std::array<quint32, 8> ONE{ 1 };

}

NEcdsaKey::NField::NField(const NNumber& modulus)
    : modulus(modulus)
{
}

NEcdsaKey::NNumber NEcdsaKey::NField::Reduce(const NNumber& number) const
{
    NNumber result = number;
    if(!IsLess(number, this->modulus))
    {
        qint64 borrow = 0;
        for(size_t index = 0; index < WORD_COUNT; index++)
        {
            borrow += static_cast<qint64>(number[index]) - this->modulus[index];
            result[index] = static_cast<quint32>(borrow);
            borrow >>= WORD_BITS;
        }
    }
    return result;
}

NEcdsaKey::NNumber NEcdsaKey::NField::Subtract(const NNumber& first, const NNumber& second) const
{
    NNumber result{};
    qint64 borrow = 0;
    for(size_t index = 0; index < WORD_COUNT; index++)
    {
        borrow += static_cast<qint64>(first[index]) - second[index];
        result[index] = static_cast<quint32>(borrow);
        borrow >>= WORD_BITS;
    }
    if(borrow < 0)
    {
        quint64 carry = 0;
        for(size_t index = 0; index < WORD_COUNT; index++)
        {
            carry += static_cast<quint64>(result[index]) + this->modulus[index];
            result[index] = static_cast<quint32>(carry);
            carry >>= WORD_BITS;
        }
    }
    return result;
}

NEcdsaKey::NNumber NEcdsaKey::NField::Add(const NNumber& first, const NNumber& second) const
{
    // The same as taking away the opposite number. This way the sum never gets too long.
    const NNumber opposite = Subtract({}, second);
    const NNumber result = Subtract(first, opposite);
    return result;
}

NEcdsaKey::NNumber NEcdsaKey::NField::Multiply(const NNumber& first, const NNumber& second) const
{
    std::array<quint32, WORD_COUNT * 2> product{};
    for(size_t row = 0; row < WORD_COUNT; row++)
    {
        quint64 carry = 0;
        for(size_t column = 0; column < WORD_COUNT; column++)
        {
            carry += static_cast<quint64>(first[row]) * second[column] + product[row + column];
            product[row + column] = static_cast<quint32>(carry);
            carry >>= WORD_BITS;
        }
        product[row + WORD_COUNT] = static_cast<quint32>(carry);
    }
    // Long division, bit by bit. Only the rest is needed.
    NNumber rest{};
    for(size_t bit = product.size() * WORD_BITS; bit-- > 0;)
    {
        quint32 next = product[bit / WORD_BITS] >> (bit % WORD_BITS) & 1;
        for(quint32& word : rest)
        {
            const quint32 top = word >> (WORD_BITS - 1);
            word = word << 1 | next;
            next = top;
        }
        if(next != 0 || !IsLess(rest, this->modulus))
        {
            qint64 borrow = 0;
            for(size_t index = 0; index < WORD_COUNT; index++)
            {
                borrow += static_cast<qint64>(rest[index]) - this->modulus[index];
                rest[index] = static_cast<quint32>(borrow);
                borrow >>= WORD_BITS;
            }
        }
    }
    return rest;
}

// By Fermat's little theorem: the power of the prime without 2
NEcdsaKey::NNumber NEcdsaKey::NField::Invert(const NNumber& number) const
{
    NNumber exponent = this->modulus;
    exponent[0] -= 2; // Both primes have a large lowest word.
    NNumber result = ONE;
    for(size_t bit = WORD_COUNT * WORD_BITS; bit-- > 0;)
    {
        result = Multiply(result, result);
        if((exponent[bit / WORD_BITS] >> (bit % WORD_BITS) & 1) != 0)
        {
            result = Multiply(result, number);
        }
    }
    return result;
}

NEcdsaKey::NEcdsaKey()
    : secret(MakeSecret())
    , open(MultiplyBase(secret))
{
}

NEcdsaKey::NNumber NEcdsaKey::FromBytes(const QByteArray& bytes)
{
    NNumber number{};
    for(size_t index = 0; index < WORD_COUNT; index++)
    {
        number[WORD_COUNT - 1 - index] = qFromBigEndian<quint32>(bytes.constData() + index * sizeof(quint32));
    }
    return number;
}

QByteArray NEcdsaKey::ToBytes(const NNumber& number)
{
    QByteArray bytes(static_cast<qsizetype>(sizeof(number)), '\0');
    for(size_t index = 0; index < WORD_COUNT; index++)
    {
        qToBigEndian(number[WORD_COUNT - 1 - index], bytes.data() + index * sizeof(quint32));
    }
    return bytes;
}

bool NEcdsaKey::IsZero(const NNumber& number)
{
    return number == NNumber{};
}

bool NEcdsaKey::IsLess(const NNumber& first, const NNumber& second)
{
    return std::ranges::lexicographical_compare(first | std::views::reverse, second | std::views::reverse);
}

NEcdsaKey::NNumber NEcdsaKey::MakeSecret()
{
    NNumber number{};
    while(IsZero(number) || !IsLess(number, ORDER))
    {
        QRandomGenerator::system()->fillRange(number.data(), static_cast<qsizetype>(number.size()));
    }
    return number;
}

NEcdsaKey::NPoint NEcdsaKey::Double(const NPoint& point)
{
    const NField field(PRIME);
    const NNumber zSquare = field.Multiply(point.z, point.z);
    const NNumber ySquare = field.Multiply(point.y, point.y);
    // 3 * (x - z^2) * (x + z^2), which is the slope because the factor of the curve is -3
    const NNumber part = field.Multiply(field.Subtract(point.x, zSquare), field.Add(point.x, zSquare));
    const NNumber slope = field.Add(field.Add(part, part), part);
    NNumber middle = field.Multiply(point.x, ySquare);
    middle = field.Add(middle, middle);
    middle = field.Add(middle, middle);
    NNumber last = field.Multiply(ySquare, ySquare);
    for(int count = 0; count < 3; count++)
    {
        last = field.Add(last, last);
    }
    NPoint result;
    result.x = field.Subtract(field.Multiply(slope, slope), field.Add(middle, middle));
    result.y = field.Subtract(field.Multiply(slope, field.Subtract(middle, result.x)), last);
    const NNumber product = field.Multiply(point.y, point.z);
    result.z = field.Add(product, product);
    return result;
}

NEcdsaKey::NPoint NEcdsaKey::Add(const NPoint& first, const NPoint& second)
{
    if(IsZero(first.z))
    {
        return second;
    }
    if(IsZero(second.z))
    {
        return first;
    }
    const NField field(PRIME);
    const NNumber firstSquare = field.Multiply(first.z, first.z);
    const NNumber secondSquare = field.Multiply(second.z, second.z);
    const NNumber firstX = field.Multiply(first.x, secondSquare);
    const NNumber secondX = field.Multiply(second.x, firstSquare);
    const NNumber firstY = field.Multiply(first.y, field.Multiply(secondSquare, second.z));
    const NNumber secondY = field.Multiply(second.y, field.Multiply(firstSquare, first.z));
    if(firstX == secondX)
    {
        return firstY == secondY ? Double(first) : NPoint();
    }
    const NNumber width = field.Subtract(secondX, firstX);
    const NNumber slope = field.Subtract(secondY, firstY);
    const NNumber widthSquare = field.Multiply(width, width);
    const NNumber widthCube = field.Multiply(widthSquare, width);
    const NNumber middle = field.Multiply(firstX, widthSquare);
    NPoint result;
    result.x = field.Subtract(field.Subtract(field.Multiply(slope, slope), widthCube), field.Add(middle, middle));
    result.y = field.Subtract(field.Multiply(slope, field.Subtract(middle, result.x)), field.Multiply(firstY, widthCube));
    result.z = field.Multiply(width, field.Multiply(first.z, second.z));
    return result;
}

NEcdsaKey::NPoint NEcdsaKey::MultiplyBase(const NNumber& factor)
{
    const NField field(PRIME);
    const NPoint base{ BASE_X, BASE_Y, ONE };
    NPoint sum;
    for(size_t bit = WORD_COUNT * WORD_BITS; bit-- > 0;)
    {
        sum = Double(sum);
        if((factor[bit / WORD_BITS] >> (bit % WORD_BITS) & 1) != 0)
        {
            sum = Add(sum, base);
        }
    }
    const NNumber inverse = field.Invert(sum.z);
    const NNumber square = field.Multiply(inverse, inverse);
    return { field.Multiply(sum.x, square), field.Multiply(sum.y, field.Multiply(square, inverse)), ONE };
}

QByteArray NEcdsaKey::GetPublicKey() const
{
    // What kind of key this is, and that both coordinates follow
    const QByteArray start = QByteArray::fromHex("3059301306072a8648ce3d020106082a8648ce3d03010703420004");
    return start + ToBytes(this->open.x) + ToBytes(this->open.y);
}

// A number in DER, without zeros in front. Another zero shows that it is not below zero.
QByteArray NEcdsaKey::MakeInteger(const NNumber& number)
{
    constexpr char KIND_INTEGER = 0x02;
    constexpr quint8 SIGN_BIT = 0x80;
    QByteArray bytes = ToBytes(number);
    while(bytes.size() > 1 && bytes.at(0) == '\0')
    {
        bytes.remove(0, 1);
    }
    if((static_cast<quint8>(bytes.at(0)) & SIGN_BIT) != 0)
    {
        bytes.prepend('\0');
    }
    return QByteArray(1, KIND_INTEGER) + static_cast<char>(bytes.size()) + bytes;
}

QByteArray NEcdsaKey::Sign(const QByteArray& hash) const
{
    constexpr char KIND_LIST = 0x30;
    const NField field(ORDER);
    const NNumber message = field.Reduce(FromBytes(hash));
    QByteArray signature;
    while(signature.size() != SIGNATURE_SIZE) // about one of two has it
    {
        const NNumber once = MakeSecret();
        const NNumber first = field.Reduce(MultiplyBase(once).x);
        const NNumber second = field.Multiply(field.Invert(once), field.Add(message, field.Multiply(first, this->secret)));
        if(!IsZero(first) && !IsZero(second))
        {
            const QByteArray numbers = MakeInteger(first) + MakeInteger(second);
            signature = QByteArray(1, KIND_LIST) + static_cast<char>(numbers.size()) + numbers;
        }
    }
    return signature;
}

}
