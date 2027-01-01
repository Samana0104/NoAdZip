#pragma once

#include <QtTypes>

namespace NoAdZip
{

// What the packing and the unpacking of single bits in WavPack have in common

// Single bits. Filters guess the next one.
class NWavpackBitFilter final
{
public:
    static constexpr int PRECISION = 20;

    // start: five levels, and a factor
    explicit NWavpackBitFilter(const std::array<quint8, 5>& start = { 128, 128, 128, 128, 128 }, qint16 factor = 0)
        : fast(start[0] << (PRECISION - 8))
        , first(start[1] << (PRECISION - 8))
        , second(start[2] << (PRECISION - 8))
        , third(start[3] << (PRECISION - 8))
        , slow(start[4] << (PRECISION - 8))
        , factor(factor)
    {
        UpdateGuess();
    }

    [[nodiscard]] size_t GetIndex() const
    {
        constexpr int INDEX_SHIFT = 8;
        return static_cast<size_t>(this->guess >> INDEX_SHIFT) & 0xFF;
    }

    void Add(bool isOne)
    {
        constexpr qint32 ONE = 1 << PRECISION;
        const qint32 mask = isOne ? -1 : 0;
        const qint32 target = isOne ? ONE : 0;
        this->byte = this->byte << 1 | (isOne ? 1 : 0);
        // The factor changes if the slope would have changed the guess.
        const qint32 after = this->guess + this->slope * 8;
        const bool isChanged = ((after ^ (after - this->slope * 16)) < 0);
        if(isChanged)
        {
            this->factor += (after ^ mask) < 0 ? -1 : 1;
        }
        this->fast += (target - this->fast) >> 6;
        this->first += (target - this->first) >> 4;
        this->second += (this->first - this->second) >> 4;
        this->third += (this->second - this->third) >> 4;
        const qint32 step = (this->third - this->slow) >> 4;
        this->slow += step;
        this->slope += (step - this->slope) >> 3;
        UpdateGuess();
    }

    // Returns the last 8 bits.
    [[nodiscard]] qint32 TakeByte()
    {
        this->factor -= (this->factor + 512) >> 10;
        UpdateGuess();
        return static_cast<qint32>(this->byte & 0xFF);
    }

private:
    void UpdateGuess()
    {
        this->guess = this->fast - this->slow + static_cast<qint32>((qint64{ this->slope } * this->factor) >> 2);
    }

    qint32 fast;
    qint32 first;
    qint32 second;
    qint32 third;
    qint32 slow;
    qint32 slope = 0;
    qint32 factor;
    qint32 guess = 0;
    quint32 byte = 0;
};

// How likely a one is, for each guess of the filters
class NWavpackBitChances final
{
public:
    static constexpr quint8 RATE_STEP = 20;

    NWavpackBitChances() = delete;

    [[nodiscard]] static std::array<qint32, 256> Make(quint8 startRate);
    // Learns from a bit.
    static void Update(qint32& chance, bool isOne)
    {
        constexpr qint32 UP = 0x010000FE;
        constexpr qint32 DOWN = 0x00010000;
        chance += ((isOne ? UP : DOWN) - chance) >> 8;
    }
};

}
