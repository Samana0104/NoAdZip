#pragma once

#include "NInputBuffer.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// Reads the numbers in a frame of Monkey's Audio: the differences between the prediction and the samples.
class NMonkeyNumbers final
{
public:
    // How often the first symbols come, as sums out of 65536. The other symbols come once.
    static constexpr size_t COMMON_COUNT = 21;
    using NSums = std::array<quint32, COMMON_COUNT + 1>;
    static constexpr NSums NEW_SUMS{ 0, 19578, 36160, 48417, 56323, 60899, 63265, 64435, 64971, 65232, 65351, 65416, 65447, 65466, 65476, 65482, 65485, 65488, 65490, 65491, 65492, 65493 };
    static constexpr quint32 LAST_SYMBOL = 63; // the real number follows

    // packed: with the bytes of each word in reading order
    NMonkeyNumbers(QByteArray packed, size_t skippedBits, int version);

    [[nodiscard]] quint32 GetCrc() const;
    [[nodiscard]] quint32 GetFlags() const;
    // Fills one or two channels. Throws DAMAGED.
    void Read(std::span<std::vector<qint32>> channels);

private:
    // Knows how large the last numbers were.
    struct NSize
    {
        unsigned bits = 10;
        quint32 sum = (1U << 10) * 16;
    };

    void ReadOldest(std::vector<qint32>& numbers);
    [[nodiscard]] quint32 ReadOld(NSize& size);
    [[nodiscard]] quint32 ReadWithBits(NSize& size);
    [[nodiscard]] quint32 ReadWithPivot(NSize& size);
    // Counts zeros up to the first one.
    [[nodiscard]] quint32 ReadZeros();
    [[nodiscard]] quint32 ReadPlainRice(unsigned size);

    // The range coder of newer versions
    void StartRange();
    [[nodiscard]] quint8 ReadByte();
    void Normalize();
    // One of count values that are equally likely
    [[nodiscard]] quint32 ReadEven(quint32 count);
    [[nodiscard]] quint32 ReadBits(unsigned size);
    [[nodiscard]] quint32 ReadSymbol(bool isNew);

    QByteArray data;
    qsizetype pos = 0;
    NInputPtr input;
    NMsbBitReader bits;
    int version;
    quint32 crc = 0;
    quint32 flags = 0;
    quint32 low = 0;
    quint32 range = 0;
    quint32 buffer = 0;
};

}
