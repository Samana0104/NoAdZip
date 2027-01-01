#include "NAacStream.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

using NTables = NAacTables;

constexpr int FACTOR_BASE = 100; // the factor of 1
constexpr int NOISE_BASE = 90;
constexpr int MAX_FACTOR = 255;

[[nodiscard]] float GetPower(int quarters)
{
    static const std::array<float, 4> PARTS{ 1, static_cast<float>(std::exp2(0.25)), static_cast<float>(std::exp2(0.5)), static_cast<float>(std::exp2(0.75)) };
    return std::ldexp(PARTS[static_cast<size_t>(quarters & 3)], quarters >> 2);
}

[[nodiscard]] float Expand(qint32 number)
{
    constexpr size_t TABLE_SIZE = 8192 + 16; // the largest number, and a pulse
    static const std::vector<float> TABLE = []
    {
        std::vector<float> table(TABLE_SIZE);
        for(size_t index = 0; index < table.size(); index++)
        {
            table[index] = static_cast<float>(std::pow(static_cast<double>(index), 4.0 / 3));
        }
        return table;
    }();
    const float value = TABLE[std::min(static_cast<size_t>(std::abs(number)), TABLE_SIZE - 1)];
    return number < 0 ? -value : value;
}

}

bool NAacLayout::IsShort() const
{
    return this->sequence == SHORT;
}

void NAacLayout::Read(NBitSpan& bits, size_t rateIndex, bool canPredict)
{
    bits.Skip(1);
    this->sequence = static_cast<NSequence>(bits.Read(2));
    this->isKaiser = bits.ReadFlag();
    this->groups.assign(1, 1);
    this->predicted.clear();
    this->resetGroup = 0;
    if(IsShort())
    {
        this->bandCount = bits.Read(4);
        for(size_t window = 1; window < NTables::SHORT_COUNT; window++)
        {
            if(bits.ReadFlag())
            {
                this->groups.back()++;
            }
            else
            {
                this->groups.push_back(1);
            }
        }
    }
    else
    {
        this->bandCount = bits.Read(6);
        if(bits.ReadFlag())
        {
            if(!canPredict)
            {
                ThrowUnsupported(QStringLiteral("AAC LTP"));
            }
            this->resetGroup = static_cast<quint8>(bits.ReadFlag() ? bits.Read(5) : 0);
            for(size_t band = 0; band < std::min(this->bandCount, NTables::GetPredictedBands(rateIndex)); band++)
            {
                this->predicted.push_back(bits.ReadFlag());
            }
        }
    }
    if(this->bandCount >= NTables::GetBands(rateIndex, IsShort()).size())
    {
        ThrowDamaged();
    }
}

quint8 NAacStream::GetBook(size_t group, size_t band) const
{
    return this->books[group * this->layout.bandCount + band];
}

int NAacStream::GetFactor(size_t group, size_t band) const
{
    return this->factors[group * this->layout.bandCount + band];
}

void NAacStream::Read(NBitSpan& bits, size_t newRateIndex, bool hasLayout, bool canPredict)
{
    this->rateIndex = newRateIndex;
    const int gain = static_cast<int>(bits.Read(8));
    if(!hasLayout)
    {
        this->layout.Read(bits, this->rateIndex, canPredict);
    }
    ReadBooks(bits);
    ReadFactors(bits, gain);
    this->pulses.clear();
    if(bits.ReadFlag())
    {
        ReadPulses(bits);
    }
    this->filters.clear();
    if(bits.ReadFlag())
    {
        ReadFilters(bits);
    }
    if(bits.ReadFlag())
    {
        ThrowUnsupported(QStringLiteral("AAC SSR"));
    }
    ReadNumbers(bits);
    if(bits.IsPastEnd())
    {
        ThrowDamaged();
    }
}

void NAacStream::ReadBooks(NBitSpan& bits)
{
    const unsigned sizeBits = this->layout.IsShort() ? 3 : 5;
    const quint32 more = (1U << sizeBits) - 1;
    this->books.clear();
    for(size_t group = 1; group <= this->layout.groups.size(); group++)
    {
        const size_t end = group * this->layout.bandCount;
        while(this->books.size() < end)
        {
            constexpr quint8 UNKNOWN = 12;
            const quint8 book = static_cast<quint8>(bits.Read(4));
            size_t size = 0;
            quint32 part = more;
            while(part == more && size <= end)
            {
                part = bits.Read(sizeBits);
                size += part;
            }
            if(book == UNKNOWN || size > end - this->books.size() || bits.IsPastEnd())
            {
                ThrowDamaged();
            }
            this->books.insert(this->books.end(), size, book);
        }
    }
}

void NAacStream::ReadFactors(NBitSpan& bits, int gain)
{
    constexpr unsigned NOISE_BITS = 9; // of the first noise
    constexpr int NOISE_START = 256;
    int factor = gain;
    int place = 0;
    int noise = gain - NOISE_BASE;
    bool isFirstNoise = true;
    this->factors.clear();
    for(const quint8 book : this->books)
    {
        int value = 0;
        if(book == NTables::NOISE && isFirstNoise)
        {
            isFirstNoise = false;
            noise += static_cast<int>(bits.Read(NOISE_BITS)) - NOISE_START;
            value = noise;
        }
        else if(book != NTables::ZERO)
        {
            const int change = static_cast<int>(NTables::GetFactorBook().Read(bits)) - NTables::FACTOR_ZERO;
            int& last = book == NTables::NOISE ? noise : book >= NTables::OPPOSITE_PLACE ? place
                                                                                         : factor;
            last += change;
            value = last;
            if(book <= NTables::LARGE && (value < 0 || value > MAX_FACTOR))
            {
                ThrowDamaged();
            }
        }
        this->factors.push_back(value);
    }
}

void NAacStream::ReadPulses(NBitSpan& bits)
{
    const std::span<const quint16> bands = NTables::GetBands(this->rateIndex, false);
    const quint32 count = bits.Read(2) + 1;
    const quint32 band = bits.Read(6);
    if(this->layout.IsShort() || band >= bands.size())
    {
        ThrowDamaged();
    }
    size_t place = bands[band];
    for(quint32 index = 0; index < count; index++)
    {
        place += bits.Read(5);
        const int size = static_cast<int>(bits.Read(4));
        if(place >= SIZE)
        {
            ThrowDamaged();
        }
        this->pulses.emplace_back(place, size);
    }
}

void NAacStream::ReadFilters(NBitSpan& bits)
{
    const bool isShort = this->layout.IsShort();
    const std::span<const quint16> bands = NTables::GetBands(this->rateIndex, isShort);
    const size_t limit = std::min(NTables::GetFilterBands(this->rateIndex, isShort), this->layout.bandCount);
    for(size_t window = 0; window < (isShort ? NTables::SHORT_COUNT : 1); window++)
    {
        const quint32 count = bits.Read(isShort ? 1 : 2);
        const unsigned precision = count == 0 ? 0 : 3 + bits.Read(1);
        size_t top = bands.size() - 1;
        for(quint32 index = 0; index < count; index++)
        {
            const size_t length = bits.Read(isShort ? 4 : 6);
            const quint32 order = bits.Read(isShort ? 3 : 5);
            const size_t bottom = top - std::min(top, length);
            if(order > 0)
            {
                NFilter filter;
                filter.isBackward = bits.ReadFlag();
                const unsigned valueBits = precision - bits.Read(1);
                filter.start = window * NTables::SHORT_SIZE + bands[std::min(bottom, limit)];
                filter.end = window * NTables::SHORT_SIZE + bands[std::min(top, limit)];
                // The factors are stored as reflections, which are turned into the ones of a usual filter.
                std::vector<float> factors;
                for(quint32 step = 0; step < order; step++)
                {
                    int value = static_cast<int>(bits.Read(valueBits));
                    value -= value >> (valueBits - 1) != 0 ? 1 << valueBits : 0;
                    const double scale = (std::ldexp(1.0, static_cast<int>(precision) - 1) + (value < 0 ? 0.5 : -0.5)) / (std::numbers::pi / 2);
                    const float reflection = static_cast<float>(std::sin(value / scale));
                    const std::vector<float> old = factors;
                    for(size_t place = 0; place < old.size(); place++)
                    {
                        factors[place] = old[place] + reflection * old[old.size() - 1 - place];
                    }
                    factors.push_back(reflection);
                }
                filter.factors = std::move(factors);
                this->filters.push_back(std::move(filter));
            }
            top = bottom;
        }
    }
}

void NAacStream::ReadNumbers(NBitSpan& bits)
{
    const std::span<const quint16> bands = NTables::GetBands(this->rateIndex, this->layout.IsShort());
    this->numbers.fill(0);
    size_t firstWindow = 0;
    for(size_t group = 0; group < this->layout.groups.size(); group++)
    {
        for(size_t band = 0; band < this->layout.bandCount; band++)
        {
            const quint8 book = GetBook(group, band);
            if(book == NTables::ZERO || book > NTables::LARGE)
            {
                continue;
            }
            const NPrefixCode& code = NTables::GetBook(book);
            const NTables::NDigits& digits = NTables::DIGITS[book];
            const size_t count = book < NTables::FIRST_PAIR ? 4 : 2;
            for(size_t window = 0; window < this->layout.groups[group]; window++)
            {
                const size_t start = (firstWindow + window) * NTables::SHORT_SIZE;
                for(size_t index = start + bands[band]; index < start + bands[band + 1]; index += count)
                {
                    quint32 symbol = code.Read(bits);
                    std::array<qint32, 4> found{};
                    for(size_t place = count; place > 0; place--)
                    {
                        found[place - 1] = static_cast<qint32>(symbol % digits.count) + digits.lowest;
                        symbol /= digits.count;
                    }
                    for(qint32& number : std::span(found).first(count))
                    {
                        const bool isNegative = digits.lowest == 0 && number != 0 && bits.ReadFlag();
                        number = isNegative ? -number : number;
                    }
                    for(size_t place = 0; place < count; place++)
                    {
                        constexpr qint32 MORE = 16;
                        qint32 number = found[place];
                        if(book == NTables::LARGE && std::abs(number) == MORE)
                        {
                            constexpr unsigned MAX_SIZE = 12;
                            unsigned size = 4;
                            while(size <= MAX_SIZE && bits.ReadFlag())
                            {
                                size++;
                            }
                            if(size > MAX_SIZE)
                            {
                                ThrowDamaged();
                            }
                            const qint32 value = static_cast<qint32>(1U << size | bits.Read(size));
                            number = number < 0 ? -value : value;
                        }
                        this->numbers[index + place] = number;
                    }
                }
            }
        }
        firstWindow += this->layout.groups[group];
    }
    for(const auto& [place, size] : this->pulses)
    {
        this->numbers[place] += this->numbers[place] > 0 ? size : -size;
    }
}

void NAacStream::MakeValues(quint32& random)
{
    this->values.fill(0);
    ForBands([this, &random](size_t group, size_t band, size_t start, size_t end)
             {
                 const quint8 book = GetBook(group, band);
                 const int factor = GetFactor(group, band);
                 const std::span<float> part = std::span(this->values).subspan(start, end - start);
                 if(book == NTables::NOISE)
                 {
                     constexpr quint32 FACTOR = 1664525;
                     constexpr quint32 STEP = 1013904223;
                     float energy = 1e-9F;
                     for(float& value : part)
                     {
                         random = random * FACTOR + STEP;
                         value = static_cast<float>(static_cast<qint32>(random)) * 0x1p-31F;
                         energy += value * value;
                     }
                     const float scale = GetPower(std::clamp(factor, -MAX_FACTOR, MAX_FACTOR)) / std::sqrt(energy);
                     for(float& value : part)
                     {
                         value *= scale;
                     }
                 }
                 else if(book != NTables::ZERO && book <= NTables::LARGE)
                 {
                     const float scale = GetPower(factor - FACTOR_BASE);
                     for(size_t index = 0; index < part.size(); index++)
                     {
                         part[index] = Expand(this->numbers[start + index]) * scale;
                     }
                 }
             });
}

void NAacStream::CopyNoise(const NAacStream& other, const std::vector<bool>& isShared)
{
    ForBands([this, &other, &isShared](size_t group, size_t band, size_t start, size_t end)
             {
                 const size_t place = group * this->layout.bandCount + band;
                 if(place < isShared.size() && isShared[place] && GetBook(group, band) == NTables::NOISE && other.GetBook(group, band) == NTables::NOISE)
                 {
                     const float scale = GetPower(std::clamp(GetFactor(group, band) - other.GetFactor(group, band), -MAX_FACTOR, MAX_FACTOR));
                     for(size_t index = start; index < end; index++)
                     {
                         this->values[index] = other.values[index] * scale;
                     }
                 }
             });
}

void NAacStream::Filter()
{
    for(const NFilter& filter : this->filters)
    {
        const size_t size = filter.end - std::min(filter.end, filter.start);
        for(size_t index = 0; index < size; index++)
        {
            const size_t place = filter.isBackward ? filter.end - 1 - index : filter.start + index;
            float& value = this->values[place];
            for(size_t step = 1; step <= std::min(index, filter.factors.size()); step++)
            {
                value -= filter.factors[step - 1] * this->values[filter.isBackward ? place + step : place - step];
            }
        }
    }
}

}
