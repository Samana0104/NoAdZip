#pragma once

#include "NInputBuffer.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// Reads the numbers in a frame of Monkey's Audio: the differences between the prediction and the samples.
class NMonkeyNumbers final
{
public:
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
