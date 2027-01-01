#pragma once

#include <QtTypes>

namespace NoAdZip
{

// What the packing and the unpacking of Monkey's Audio have in common

class NMonkeySign final
{
public:
    NMonkeySign() = delete;

    [[nodiscard]] static int Get(qint64 number)
    {
        return (number > 0) - (number < 0);
    }
};

// A long filter whose factors move by small steps. The slow levels use up to three of them.
class NMonkeyLongFilter final
{
public:
    struct NSettings
    {
        size_t order;
        unsigned shift;
    };

    NMonkeyLongFilter(const NSettings& settings, bool isNew, bool hasWideRounding)
        : order(settings.order)
        , shift(settings.shift)
        , isNew(isNew)
        , hasWideRounding(hasWideRounding)
        , factors(order)
        , past(order + BUFFER_SIZE)
        , steps(order + BUFFER_SIZE)
        , position(order)
    {
    }

    // The filters for a level, in the order of the unpacking
    [[nodiscard]] static const std::vector<NSettings>& GetSettings(int level)
    {
        constexpr int LEVEL_STEP = 1000;
        static const std::array<std::vector<NSettings>, 5> SETTINGS{ { {}, { { 16, 11 } }, { { 64, 11 } }, { { 32, 10 }, { 256, 13 } }, { { 16, 11 }, { 256, 13 }, { 1280, 15 } } } };
        return SETTINGS[static_cast<size_t>(level / LEVEL_STEP - 1)];
    }

    void Unpack(std::span<qint32> numbers)
    {
        for(qint32& number : numbers)
        {
            const qint32 predicted = Predict();
            const int sign = NMonkeySign::Get(number);
            number = static_cast<qint32>(static_cast<quint32>(number) + static_cast<quint32>(predicted));
            Learn(sign, number);
        }
    }

    // The opposite
    void Pack(std::span<qint32> numbers)
    {
        for(qint32& number : numbers)
        {
            const qint32 result = number;
            number = static_cast<qint32>(static_cast<quint32>(number) - static_cast<quint32>(Predict()));
            Learn(NMonkeySign::Get(number), result);
        }
    }

private:
    static constexpr size_t BUFFER_SIZE = 4096;

    [[nodiscard]] qint32 Predict() const
    {
        const qint16* const samples = this->past.data() + this->position - this->order;
        const qint16* const used = this->factors.data();
        quint32 sum = 0;
        for(size_t index = 0; index < this->order; index++)
        {
            sum += static_cast<quint32>(samples[index] * used[index]);
        }
        const quint32 half = 1U << (this->shift - 1);
        const qint64 rounded = this->hasWideRounding ? qint64{ static_cast<qint32>(sum) } + half : static_cast<qint32>(sum + half);
        return static_cast<qint32>(rounded >> this->shift);
    }

    // sign: of the error of the prediction
    void Learn(int sign, qint32 result)
    {
        const qint16* const changes = this->steps.data() + this->position - this->order;
        qint16* const used = this->factors.data();
        if(sign > 0)
        {
            for(size_t index = 0; index < this->order; index++)
            {
                used[index] = static_cast<qint16>(used[index] + changes[index]);
            }
        }
        else if(sign < 0)
        {
            for(size_t index = 0; index < this->order; index++)
            {
                used[index] = static_cast<qint16>(used[index] - changes[index]);
            }
        }
        Remember(result);
    }

    void Remember(qint32 result)
    {
        qint16* const step = this->steps.data() + this->position;
        this->past[this->position] = static_cast<qint16>(std::clamp<qint32>(result, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max()));
        // Older steps count less.
        if(this->isNew)
        {
            const qint64 size = std::abs(qint64{ result });
            const int more = (size > this->average * 3 ? 1 : 0) + (size > this->average + this->average / 3 ? 1 : 0);
            *step = static_cast<qint16>(NMonkeySign::Get(result) * (8 << more));
            this->average += (size - this->average) / 16;
            for(const size_t back : { 1, 2, 8 })
            {
                step[-static_cast<ptrdiff_t>(back)] >>= 1;
            }
        }
        else
        {
            *step = static_cast<qint16>(NMonkeySign::Get(result) * 4);
            step[-4] >>= 1;
            step[-8] >>= 1;
        }
        this->position++;
        if(this->position == this->past.size())
        {
            std::ranges::copy(std::span(this->past).last(this->order), this->past.begin());
            std::ranges::copy(std::span(this->steps).last(this->order), this->steps.begin());
            this->position = this->order;
        }
    }

    size_t order;
    unsigned shift;
    bool isNew;
    bool hasWideRounding;
    std::vector<qint16> factors;
    std::vector<qint16> past;
    std::vector<qint16> steps;
    size_t position;
    qint64 average = 0;
};

// The last step of the newest versions. Each channel also looks at the other one.
class NMonkeyLastFilter final
{
public:
    explicit NMonkeyLastFilter(bool isWide)
        : isWide(isWide)
    {
    }

    // other: the last result of the other channel, or nullopt for one channel
    [[nodiscard]] qint64 Unpack(qint32 number, std::optional<qint64> other)
    {
        const qint64 sum = Predict(other);
        this->last = this->isWide ? number + (sum >> SHIFT) : static_cast<qint32>(static_cast<quint32>(number) + static_cast<quint32>(static_cast<qint32>(sum) >> SHIFT));
        this->result = Limit(this->last + GetKept());
        Learn(NMonkeySign::Get(number), other.has_value());
        return this->result;
    }

    // The opposite, with 32 bits
    [[nodiscard]] qint32 Pack(qint32 sample, std::optional<qint64> other)
    {
        const qint64 sum = Predict(other);
        this->last = static_cast<qint32>(sample - GetKept());
        this->result = sample;
        const qint32 number = static_cast<qint32>(this->last - (static_cast<qint32>(sum) >> SHIFT));
        Learn(NMonkeySign::Get(number), other.has_value());
        return number;
    }

    [[nodiscard]] qint64 GetResult() const
    {
        return this->result;
    }

private:
    static constexpr int SHIFT = 10;

    template <size_t SIZE>
    struct NPart
    {
        std::array<qint64, SIZE> past{}; // the newest one first. The others are differences.
        std::array<qint64, SIZE> factors{};
    };

    // Early programs used 32 bits, and damaged files would need more than 64.
    [[nodiscard]] qint64 Limit(qint64 number) const
    {
        constexpr qint64 MAX = 1LL << 40;
        return this->isWide ? std::clamp(number, -MAX, MAX) : static_cast<qint32>(number);
    }

    // Most of the last result is added again.
    [[nodiscard]] qint64 GetKept() const
    {
        return Limit(this->result * 31) >> 5;
    }

    [[nodiscard]] qint64 Predict(std::optional<qint64> other)
    {
        Push(this->own, this->last);
        qint64 sum = Predict(this->own);
        if(other)
        {
            Push(this->cross, *other - ((this->lastOther * 31) >> 5));
            this->lastOther = *other;
            const qint64 crossSum = Predict(this->cross);
            sum = this->isWide ? sum + (crossSum >> 1) : qint64{ static_cast<qint32>(sum) } + (static_cast<qint32>(crossSum) >> 1);
        }
        return sum;
    }

    void Learn(int sign, bool hasOther)
    {
        Adapt(this->own, sign);
        if(hasOther)
        {
            Adapt(this->cross, sign);
        }
    }

    template <size_t SIZE>
    void Push(NPart<SIZE>& part, qint64 number)
    {
        const qint64 newest = Limit(number);
        std::shift_right(part.past.begin(), part.past.end(), 1);
        part.past[0] = newest;
        part.past[1] = Limit(newest - part.past[1]);
    }

    template <size_t SIZE>
    [[nodiscard]] static qint64 Predict(const NPart<SIZE>& part)
    {
        qint64 sum = 0;
        for(size_t index = 0; index < SIZE; index++)
        {
            sum += part.past[index] * part.factors[index];
        }
        return sum;
    }

    template <size_t SIZE>
    static void Adapt(NPart<SIZE>& part, int sign)
    {
        for(size_t index = 0; index < SIZE; index++)
        {
            part.factors[index] += NMonkeySign::Get(part.past[index]) * sign;
        }
    }

    bool isWide;
    NPart<4> own{ {}, { 360, 317, -109, 98 } };
    NPart<5> cross;
    qint64 last = 0;
    qint64 lastOther = 0;
    qint64 result = 0;
};

}
