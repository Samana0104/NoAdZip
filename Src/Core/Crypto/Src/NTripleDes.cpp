#include "NTripleDes.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

// The tables of the standard (FIPS 46-3). Bit 1 is the highest bit.
constexpr std::array<quint8, 64> FIRST_ORDER{
    58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
    57, 49, 41, 33, 25, 17, 9, 1, 59, 51, 43, 35, 27, 19, 11, 3, 61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7
};
constexpr std::array<quint8, 64> LAST_ORDER{
    40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31, 38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
    36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27, 34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9, 49, 17, 57, 25
};
constexpr std::array<quint8, 48> EXPANSION{
    32, 1, 2, 3, 4, 5, 4, 5, 6, 7, 8, 9, 8, 9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1
};
constexpr std::array<quint8, 32> ROUND_ORDER{
    16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10, 2, 8, 24, 14, 32, 27, 3, 9, 19, 13, 30, 6, 22, 11, 4, 25
};
constexpr std::array<quint8, 56> KEY_ORDER{
    57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18, 10, 2, 59, 51, 43, 35, 27, 19, 11, 3, 60, 52, 44, 36,
    63, 55, 47, 39, 31, 23, 15, 7, 62, 54, 46, 38, 30, 22, 14, 6, 61, 53, 45, 37, 29, 21, 13, 5, 28, 20, 12, 4
};
constexpr std::array<quint8, 48> ROUND_KEY_ORDER{
    14, 17, 11, 24, 1, 5, 3, 28, 15, 6, 21, 10, 23, 19, 12, 4, 26, 8, 16, 7, 27, 20, 13, 2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32
};
constexpr std::array<int, 16> KEY_SHIFTS{ 1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1 };
constexpr std::array<std::array<quint8, 64>, 8> BOXES{ {
    { 14, 4, 13, 1, 2, 15, 11, 8, 3, 10, 6, 12, 5, 9, 0, 7, 0, 15, 7, 4, 14, 2, 13, 1, 10, 6, 12, 11, 9, 5, 3, 8,
      4, 1, 14, 8, 13, 6, 2, 11, 15, 12, 9, 7, 3, 10, 5, 0, 15, 12, 8, 2, 4, 9, 1, 7, 5, 11, 3, 14, 10, 0, 6, 13 },
    { 15, 1, 8, 14, 6, 11, 3, 4, 9, 7, 2, 13, 12, 0, 5, 10, 3, 13, 4, 7, 15, 2, 8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
      0, 14, 7, 11, 10, 4, 13, 1, 5, 8, 12, 6, 9, 3, 2, 15, 13, 8, 10, 1, 3, 15, 4, 2, 11, 6, 7, 12, 0, 5, 14, 9 },
    { 10, 0, 9, 14, 6, 3, 15, 5, 1, 13, 12, 7, 11, 4, 2, 8, 13, 7, 0, 9, 3, 4, 6, 10, 2, 8, 5, 14, 12, 11, 15, 1,
      13, 6, 4, 9, 8, 15, 3, 0, 11, 1, 2, 12, 5, 10, 14, 7, 1, 10, 13, 0, 6, 9, 8, 7, 4, 15, 14, 3, 11, 5, 2, 12 },
    { 7, 13, 14, 3, 0, 6, 9, 10, 1, 2, 8, 5, 11, 12, 4, 15, 13, 8, 11, 5, 6, 15, 0, 3, 4, 7, 2, 12, 1, 10, 14, 9,
      10, 6, 9, 0, 12, 11, 7, 13, 15, 1, 3, 14, 5, 2, 8, 4, 3, 15, 0, 6, 10, 1, 13, 8, 9, 4, 5, 11, 12, 7, 2, 14 },
    { 2, 12, 4, 1, 7, 10, 11, 6, 8, 5, 3, 15, 13, 0, 14, 9, 14, 11, 2, 12, 4, 7, 13, 1, 5, 0, 15, 10, 3, 9, 8, 6,
      4, 2, 1, 11, 10, 13, 7, 8, 15, 9, 12, 5, 6, 3, 0, 14, 11, 8, 12, 7, 1, 14, 2, 13, 6, 15, 0, 9, 10, 4, 5, 3 },
    { 12, 1, 10, 15, 9, 2, 6, 8, 0, 13, 3, 4, 14, 7, 5, 11, 10, 15, 4, 2, 7, 12, 9, 5, 6, 1, 13, 14, 0, 11, 3, 8,
      9, 14, 15, 5, 2, 8, 12, 3, 7, 0, 4, 10, 1, 13, 11, 6, 4, 3, 2, 12, 9, 5, 15, 10, 11, 14, 1, 7, 6, 0, 8, 13 },
    { 4, 11, 2, 14, 15, 0, 8, 13, 3, 12, 9, 7, 5, 10, 6, 1, 13, 0, 11, 7, 4, 9, 1, 10, 14, 3, 5, 12, 2, 15, 8, 6,
      1, 4, 11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5, 9, 2, 6, 11, 13, 8, 1, 4, 10, 7, 9, 5, 0, 15, 14, 2, 3, 12 },
    { 13, 2, 8, 4, 6, 15, 11, 1, 10, 9, 3, 14, 5, 0, 12, 7, 1, 15, 13, 8, 10, 3, 7, 4, 12, 5, 6, 11, 0, 14, 9, 2,
      7, 11, 4, 1, 9, 12, 14, 2, 0, 6, 10, 13, 15, 3, 5, 8, 2, 1, 14, 7, 4, 10, 8, 13, 15, 12, 9, 0, 3, 5, 6, 11 },
} };

// Takes the bits of a value of width bits in another order.
template <size_t COUNT>
quint64 Reorder(quint64 value, unsigned width, const std::array<quint8, COUNT>& order)
{
    quint64 result = 0;
    for(const quint8 bit : order)
    {
        result = (result << 1) | ((value >> (width - bit)) & 1);
    }
    return result;
}

quint32 Mix(quint32 half, quint64 key)
{
    const quint64 wide = Reorder(half, 32, EXPANSION) ^ key;
    quint32 mixed = 0;
    for(size_t box = 0; box < BOXES.size(); box++)
    {
        const quint32 bits = static_cast<quint32>(wide >> (42 - 6 * box)) & 0x3F;
        // The outer two bits choose the row.
        const quint32 row = ((bits >> 4) & 2) | (bits & 1);
        mixed = (mixed << 4) | BOXES[box][row * 16 + ((bits >> 1) & 0xF)];
    }
    const quint64 result = Reorder(mixed, 32, ROUND_ORDER);
    return static_cast<quint32>(result);
}

}

NTripleDes::NTripleDes(const QByteArray& key)
{
    Q_ASSERT(key.size() == KEY_SIZE);
    for(size_t index = 0; index < this->keys.size(); index++)
    {
        this->keys[index] = MakeRoundKeys(qFromBigEndian<quint64>(key.constData() + index * sizeof(quint64)));
    }
}

NTripleDes::NRoundKeys NTripleDes::MakeRoundKeys(quint64 key)
{
    constexpr unsigned HALF_BITS = 28;
    constexpr quint64 HALF_MASK = (1U << HALF_BITS) - 1;
    const quint64 ordered = Reorder(key, 64, KEY_ORDER);
    quint64 left = ordered >> HALF_BITS;
    quint64 right = ordered & HALF_MASK;
    NRoundKeys roundKeys{};
    for(size_t round = 0; round < roundKeys.size(); round++)
    {
        const int shift = KEY_SHIFTS[round];
        left = ((left << shift) | (left >> (HALF_BITS - shift))) & HALF_MASK;
        right = ((right << shift) | (right >> (HALF_BITS - shift))) & HALF_MASK;
        roundKeys[round] = Reorder(left << HALF_BITS | right, 2 * HALF_BITS, ROUND_KEY_ORDER);
    }
    return roundKeys;
}

quint64 NTripleDes::RunRounds(quint64 block, const NRoundKeys& keys, bool isDecrypting)
{
    const quint64 ordered = Reorder(block, 64, FIRST_ORDER);
    quint32 left = static_cast<quint32>(ordered >> 32);
    quint32 right = static_cast<quint32>(ordered);
    for(size_t round = 0; round < keys.size(); round++)
    {
        const quint32 mixed = left ^ Mix(right, keys[isDecrypting ? keys.size() - 1 - round : round]);
        left = right;
        right = mixed;
    }
    const quint64 result = Reorder(quint64{ right } << 32 | left, 64, LAST_ORDER);
    return result;
}

quint64 NTripleDes::RunOnce(quint64 block)
{
    const quint64 ordered = Reorder(block, 64, FIRST_ORDER);
    const quint32 right = static_cast<quint32>(ordered);
    const quint32 left = static_cast<quint32>(ordered >> 32) ^ Mix(right, 0);
    const quint64 result = Reorder(quint64{ left } << 32 | right, 64, LAST_ORDER);
    return result;
}

quint64 NTripleDes::Encrypt(quint64 block) const
{
    block = RunRounds(block, this->keys[0], false);
    block = RunRounds(block, this->keys[1], true);
    block = RunRounds(block, this->keys[2], false);
    return block;
}

QByteArray NTripleDes::DecryptChain(const QByteArray& data, const QByteArray& startBlock) const
{
    QByteArray result(data.size() / static_cast<qsizetype>(BLOCK_SIZE) * static_cast<qsizetype>(BLOCK_SIZE), Qt::Uninitialized);
    quint64 previous = qFromBigEndian<quint64>(startBlock.constData());
    for(qsizetype pos = 0; pos < result.size(); pos += static_cast<qsizetype>(BLOCK_SIZE))
    {
        const quint64 encrypted = qFromBigEndian<quint64>(data.constData() + pos);
        quint64 block = RunRounds(encrypted, this->keys[2], true);
        block = RunRounds(block, this->keys[1], false);
        block = RunRounds(block, this->keys[0], true);
        qToBigEndian<quint64>(block ^ previous, result.data() + pos);
        previous = encrypted;
    }
    return result;
}

}
