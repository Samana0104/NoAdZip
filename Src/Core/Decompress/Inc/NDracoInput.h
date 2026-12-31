#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Reads the parts of a Draco file. Reading past the end throws DAMAGED.
class NDracoInput final
{
public:
    explicit NDracoInput(std::span<const quint8> data);

    [[nodiscard]] quint8 ReadU8();
    [[nodiscard]] quint32 ReadU32();
    [[nodiscard]] float ReadFloat();
    // Seven bits in each byte
    [[nodiscard]] quint64 ReadNumber();
    // A number that says how many things follow. Throws TOO_LARGE above the limit of this app.
    [[nodiscard]] quint32 ReadCount();
    [[nodiscard]] std::span<const quint8> ReadBytes(quint64 size);
    [[nodiscard]] std::span<const quint8> GetRest() const;

    // Numbers that are packed with their probabilities. width: how many numbers belong together
    [[nodiscard]] std::vector<quint32> ReadSymbols(size_t count, size_t width);

private:
    std::span<const quint8> data;
    size_t pos = 0;
};

// The bits of a buffer, from the lowest one of each byte
class NDracoBits final
{
public:
    explicit NDracoBits(std::span<const quint8> data);

    [[nodiscard]] quint32 Read(int count);
    [[nodiscard]] size_t GetUsedBytes() const;

private:
    std::span<const quint8> data;
    size_t pos = 0; // in bits
};

// Bits that are packed with the probability of a zero. The default gives an error for every read.
class NDracoFlags final
{
public:
    NDracoFlags() = default;
    explicit NDracoFlags(NDracoInput& input);

    [[nodiscard]] bool Read();

private:
    std::span<const quint8> data;
    size_t left = 0; // the buffer is read from its end
    quint32 state = 0;
    quint32 oneChance = 0;
};

}
