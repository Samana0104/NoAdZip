#include "NRipemd160.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCK_SIZE = 64;
constexpr size_t WORDS = BLOCK_SIZE / sizeof(quint32);
constexpr size_t STEPS = 80;
constexpr size_t STEPS_PER_ROUND = 16;

using NState = std::array<quint32, 5>;
using NSteps = std::array<quint8, STEPS>;

constexpr NState START{ 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };

// There are two lines of steps, which use the words of the data in different orders.
constexpr NSteps LEFT_WORDS{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 7, 4, 13, 1, 10, 6, 15, 3, 12, 0, 9, 5, 2, 14, 11, 8, 3, 10, 14, 4, 9, 15, 8, 1, 2, 7, 0, 6, 13, 11, 5, 12, 1, 9, 11, 10, 0, 8, 12, 4, 13, 3, 7, 15, 14, 5, 6, 2, 4, 0, 5, 9, 7, 12, 2, 10, 14, 1, 3, 8, 11, 6, 15, 13 };
constexpr NSteps RIGHT_WORDS{ 5, 14, 7, 0, 9, 2, 11, 4, 13, 6, 15, 8, 1, 10, 3, 12, 6, 11, 3, 7, 0, 13, 5, 10, 14, 15, 8, 12, 4, 9, 1, 2, 15, 5, 1, 3, 7, 14, 6, 9, 11, 8, 12, 2, 10, 0, 4, 13, 8, 6, 4, 1, 3, 11, 15, 0, 5, 12, 2, 13, 9, 7, 10, 14, 12, 15, 10, 4, 1, 5, 8, 7, 6, 2, 13, 14, 0, 3, 9, 11 };
constexpr NSteps LEFT_TURNS{ 11, 14, 15, 12, 5, 8, 7, 9, 11, 13, 14, 15, 6, 7, 9, 8, 7, 6, 8, 13, 11, 9, 7, 15, 7, 12, 15, 9, 11, 7, 13, 12, 11, 13, 6, 7, 14, 9, 13, 15, 14, 8, 13, 6, 5, 12, 7, 5, 11, 12, 14, 15, 14, 15, 9, 8, 9, 14, 5, 6, 8, 6, 5, 12, 9, 15, 5, 11, 6, 8, 13, 12, 5, 12, 13, 14, 11, 8, 5, 6 };
constexpr NSteps RIGHT_TURNS{ 8, 9, 9, 11, 13, 15, 15, 5, 7, 7, 8, 11, 14, 14, 12, 6, 9, 13, 15, 7, 12, 8, 9, 11, 7, 7, 12, 7, 6, 15, 13, 11, 9, 7, 15, 11, 8, 6, 6, 14, 12, 13, 5, 14, 13, 13, 7, 5, 15, 5, 8, 11, 14, 14, 6, 14, 6, 9, 12, 9, 12, 5, 15, 8, 8, 5, 12, 9, 12, 5, 14, 6, 8, 13, 6, 5, 15, 13, 11, 11 };
constexpr std::array<quint32, 5> LEFT_SUMS{ 0, 0x5A827999, 0x6ED9EBA1, 0x8F1BBCDC, 0xA953FD4E };
constexpr std::array<quint32, 5> RIGHT_SUMS{ 0x50A28BE6, 0x5C4DD124, 0x6D703EF3, 0x7A6D76E9, 0 };

quint32 Choose(size_t kind, quint32 x, quint32 y, quint32 z)
{
    switch(kind)
    {
    case 0:
        return x ^ y ^ z;
    case 1:
        return (x & y) | (~x & z);
    case 2:
        return (x | ~y) ^ z;
    case 3:
        return (x & z) | (y & ~z);
    default:
        return x ^ (y | ~z);
    }
}

void Step(NState& state, quint32 added, quint32 choice, int turn)
{
    constexpr int TURN = 10;
    const quint32 sum = std::rotl(state[0] + choice + added, turn) + state[4];
    state = { state[4], sum, state[1], std::rotl(state[2], TURN), state[3] };
}

void Compress(NState& state, const quint8* block)
{
    constexpr size_t LAST_KIND = 4;
    std::array<quint32, WORDS> words;
    qFromLittleEndian<quint32>(block, WORDS, words.data());
    NState left = state;
    NState right = state;
    for(size_t step = 0; step < STEPS; step++)
    {
        const size_t round = step / STEPS_PER_ROUND;
        Step(left, words[LEFT_WORDS[step]] + LEFT_SUMS[round], Choose(round, left[1], left[2], left[3]), LEFT_TURNS[step]);
        Step(right, words[RIGHT_WORDS[step]] + RIGHT_SUMS[round], Choose(LAST_KIND - round, right[1], right[2], right[3]), RIGHT_TURNS[step]);
    }
    state = { state[1] + left[2] + right[3], state[2] + left[3] + right[4], state[3] + left[4] + right[0], state[4] + left[0] + right[1], state[0] + left[1] + right[2] };
}

// Hashes the end of the data. before: the size of what the state has seen
QByteArray Finish(NState state, QByteArray data, quint64 before)
{
    constexpr quint64 BYTE_BITS = 8;
    const quint64 bits = (before + static_cast<quint64>(data.size())) * BYTE_BITS;
    data += static_cast<char>(0x80);
    while(data.size() % BLOCK_SIZE != BLOCK_SIZE - sizeof(bits))
    {
        data += '\0';
    }
    std::array<char, sizeof(bits)> size;
    qToLittleEndian(bits, size.data());
    data += QByteArrayView(size);
    for(qsizetype pos = 0; pos < data.size(); pos += BLOCK_SIZE)
    {
        Compress(state, reinterpret_cast<const quint8*>(data.constData()) + pos);
    }
    QByteArray hash(NRipemd160::HASH_SIZE, '\0');
    qToLittleEndian<quint32>(state.data(), static_cast<qsizetype>(state.size()), hash.data());
    return hash;
}

// What the hash looks like after one block with the key
NState StartWith(QByteArray key, char mask)
{
    key.resize(BLOCK_SIZE, '\0');
    for(char& byte : key)
    {
        byte = static_cast<char>(byte ^ mask);
    }
    NState state = START;
    Compress(state, reinterpret_cast<const quint8*>(key.constData()));
    return state;
}

}

QByteArray NRipemd160::Hash(const QByteArray& data)
{
    const QByteArray hash = Finish(START, data, 0);
    return hash;
}

QByteArray NRipemd160::MakeKey(const QByteArray& password, const QByteArray& salt, const int rounds, const qsizetype size)
{
    const QByteArray start = password.size() > static_cast<qsizetype>(BLOCK_SIZE) ? Hash(password) : password;
    const NState inner = StartWith(start, 0x36);
    const NState outer = StartWith(start, 0x5C);
    QByteArray key;
    for(quint32 block = 1; key.size() < size; block++)
    {
        std::array<char, sizeof(block)> number;
        qToBigEndian(block, number.data());
        QByteArray last = salt + QByteArrayView(number);
        QByteArray sum(HASH_SIZE, '\0');
        for(int round = 0; round < rounds; round++)
        {
            last = Finish(outer, Finish(inner, last, BLOCK_SIZE), BLOCK_SIZE);
            for(qsizetype index = 0; index < sum.size(); index++)
            {
                sum[index] = static_cast<char>(sum.at(index) ^ last.at(index));
            }
        }
        key += sum;
    }
    key.truncate(size);
    return key;
}

}
