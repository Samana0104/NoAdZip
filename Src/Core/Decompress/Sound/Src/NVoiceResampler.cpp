#include "NVoiceResampler.h"

#include "NVoiceMath.h"
#include "NVoiceTables.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 TARGET = 48000;
constexpr unsigned PLACE_BITS = 16;

[[nodiscard]] size_t GetDelay(quint32 rate)
{
    constexpr quint32 MIDDLE_RATE = 12000;
    constexpr size_t MIDDLE_DELAY = 4;
    constexpr size_t HIGH_DELAY = 7;
    return rate < MIDDLE_RATE ? 0 : rate == MIDDLE_RATE ? MIDDLE_DELAY
                                                        : HIGH_DELAY;
}

}

void NVoiceResampler::SetRate(quint32 rate)
{
    if(this->rate != rate)
    {
        this->rate = rate;
        this->late.assign(GetDelay(rate), 0);
        this->states = {};
        this->last.fill(0);
    }
}

void NVoiceResampler::Add(std::span<const qint16> samples, std::vector<float>& out)
{
    constexpr quint32 PARTS = 1000;
    constexpr size_t LARGE = 10;
    std::vector<qint16> input = this->late;
    input.insert(input.end(), samples.begin(), samples.end());
    this->late.assign(input.end() - static_cast<ptrdiff_t>(this->late.size()), input.end());
    // One millisecond, and then parts of 10. Each part starts at a whole place, which matters for the lowest bits.
    size_t size = this->rate / PARTS;
    for(size_t pos = 0; pos < samples.size(); pos += size)
    {
        size = std::min(pos == 0 ? size : this->rate / PARTS * LARGE, samples.size() - pos);
        AddPart(std::span(input).subspan(pos, size), out);
    }
}

// Puts a sample between each pair of them. Both halves of the filter only delay the sound, by different parts of a sample.
void NVoiceResampler::Double(std::span<const qint16> samples, std::vector<qint16>& out)
{
    constexpr unsigned BITS = 10;
    static constexpr std::array<std::array<qint32, 3>, 2> FACTORS{ { { 1746, 14986, 39083 }, { 6854, 25769, 55542 } } };
    for(const qint16 sample : samples)
    {
        for(size_t half = 0; half < this->states.size(); half++)
        {
            qint32 value = qint32{ sample } * (1 << BITS);
            for(size_t stage = 0; stage < this->states[half].size(); stage++)
            {
                qint32& state = this->states[half][stage];
                const qint32 part = NVoiceMath::Multiply(value - state, FACTORS[half][stage]);
                const qint32 next = state + part;
                state = value + part;
                value = next;
            }
            out.push_back(NVoiceMath::LimitSample(NVoiceMath::Round(value, BITS)));
        }
    }
}

void NVoiceResampler::AddPart(std::span<const qint16> samples, std::vector<float>& out)
{
    constexpr float FULL_SIZE = 32768;
    constexpr unsigned BITS = 15;
    const auto& filters = NVoiceTables::RATE_FILTER;
    std::vector<qint16> doubled(this->last.begin(), this->last.end());
    Double(samples, doubled);
    const quint32 step = ((this->rate * 2 << PLACE_BITS) + TARGET - 1) / TARGET;
    const quint32 end = static_cast<quint32>(samples.size() * 2) << PLACE_BITS;
    for(quint32 place = 0; place < end; place += step)
    {
        const qint16* const from = doubled.data() + (place >> PLACE_BITS);
        const size_t filter = (place & ((1U << PLACE_BITS) - 1)) * filters.size() >> PLACE_BITS;
        qint32 sum = 0;
        for(size_t index = 0; index < FILTER_SIZE / 2; index++)
        {
            sum += from[index] * filters[filter][index] + from[FILTER_SIZE - 1 - index] * filters[filters.size() - 1 - filter][index];
        }
        out.push_back(static_cast<float>(NVoiceMath::LimitSample(NVoiceMath::Round(sum, BITS))) / FULL_SIZE);
    }
    std::copy(doubled.end() - static_cast<ptrdiff_t>(this->last.size()), doubled.end(), this->last.begin());
}

}
