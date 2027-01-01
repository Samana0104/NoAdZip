#pragma once

#include "NTtaBlock.h"

namespace NoAdZip
{

// Guesses how many bits the next number needs, from the size of the last ones.
class NTtaSize final
{
public:
    [[nodiscard]] unsigned GetBits() const
    {
        return this->bits;
    }

    void Update(quint32 value)
    {
        constexpr unsigned SPEED = 4;
        constexpr unsigned MAX_BITS = 27; // larger sums would not fit
        this->sum += value - (this->sum >> SPEED);
        if(this->bits > 0 && this->sum < 1U << (this->bits + SPEED))
        {
            this->bits--;
        }
        else if(this->bits < MAX_BITS && this->sum > 1U << (this->bits + SPEED + 1))
        {
            this->bits++;
        }
    }

private:
    static constexpr unsigned START_BITS = 10;

    unsigned bits = START_BITS;
    quint32 sum = 1U << (START_BITS + 4);
};

// Predicts a sample from the ones before it. The factors adapt to the sound.
class NTtaFilter final
{
public:
    NTtaFilter(unsigned sampleSize, const NTtaBlock::NKey& key)
        : shift(sampleSize == 2 ? 9 : sampleSize == 4 ? 12
                                                      : 10)
    {
        std::ranges::copy(key, this->factors.begin());
    }

    // The part of the last sample that is not coded again
    [[nodiscard]] static qint32 GetKept(qint32 last, unsigned sampleSize)
    {
        const unsigned lessShift = sampleSize == 1 ? 4 : 5;
        const qint64 kept = sampleSize == 4 ? last : (last * ((1LL << lessShift) - 1)) >> lessShift;
        return static_cast<qint32>(kept);
    }

    // The next sample as far as it is known. Update has to follow.
    [[nodiscard]] qint32 Predict()
    {
        const quint32 direction = static_cast<quint32>((this->lastError > 0) - (this->lastError < 0));
        quint32 sum = 1U << (this->shift - 1);
        for(size_t index = 0; index < COUNT; index++)
        {
            this->factors[index] += this->steps[index] * direction;
            sum += this->history[index] * this->factors[index];
        }
        return static_cast<qint32>(sum) >> this->shift;
    }

    // error: what the prediction was wrong by
    void Update(qint32 error, qint32 sample)
    {
        // The older half holds past values, the newer half holds the last sample and its differences.
        std::shift_left(this->steps.begin(), this->steps.begin() + 5, 1);
        this->steps[4] = GetSign(this->history[4]);
        this->steps[5] = GetSign(this->history[5]) * 2;
        this->steps[6] = GetSign(this->history[6]) * 2;
        this->steps[7] = GetSign(this->history[7]) * 4;
        std::shift_left(this->history.begin(), this->history.begin() + 5, 1);
        const quint32 first = static_cast<quint32>(sample) - this->history[7];
        const quint32 second = first - this->history[6];
        const quint32 third = second - this->history[5];
        this->history[7] = static_cast<quint32>(sample);
        this->history[6] = first;
        this->history[5] = second;
        this->history[4] = third;
        this->lastError = error;
    }

private:
    static constexpr size_t COUNT = 8;

    // 1 or -1. Zero counts as positive.
    [[nodiscard]] static quint32 GetSign(quint32 value)
    {
        return static_cast<qint32>(value) < 0 ? ~0U : 1U;
    }

    // Without a sign, because the numbers may overflow.
    std::array<quint32, COUNT> factors{};
    std::array<quint32, COUNT> steps{};
    std::array<quint32, COUNT> history{};
    qint32 lastError = 0;
    unsigned shift;
};

}
