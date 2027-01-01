#include "NWaveReader.h"

#include "NSoundSpeakers.h"

namespace NoAdZip
{

namespace
{

constexpr double ZERO_CROSSINGS = 32; // of the filter on each side
constexpr size_t STEPS = 1024;        // of the table between two of them

// The filter for a new rate: a wave that falls to zero, by the distance
[[nodiscard]] const std::vector<float>& GetFilter()
{
    static const std::vector<float> FILTER = []
    {
        constexpr double SHAPE = 9; // the higher, the less gets through behind the limit
        constexpr size_t COUNT = static_cast<size_t>(ZERO_CROSSINGS) * STEPS;
        std::vector<float> filter(COUNT + 2);
        const auto bessel = [](double value)
        {
            double sum = 1;
            double part = 1;
            for(int index = 1; index < 50; index++)
            {
                part *= value / 2 / index;
                sum += part * part;
            }
            return sum;
        };
        for(size_t index = 0; index < COUNT; index++)
        {
            const double distance = static_cast<double>(index) / STEPS;
            const double angle = std::numbers::pi * distance;
            const double place = distance / ZERO_CROSSINGS;
            const double wave = index == 0 ? 1 : std::sin(angle) / angle;
            filter[index] = static_cast<float>(wave * bessel(SHAPE * std::sqrt(1 - place * place)) / bessel(SHAPE));
        }
        return filter;
    }();
    return FILTER;
}

// Where the filter ends, as a part of the highest tone. The sound above it is lost.
constexpr double PASS = 0.95;

}

NWaveReader::NWaveReader(NSourcePtr source, const NSoundFormat& format, unsigned channels, quint32 rate)
    : reader(std::move(source), format)
    , format(format)
    , channels(channels)
    , rate(rate)
{
    if(format.channels != channels)
    {
        MakeMix(NSoundSpeakers::Get(format));
    }
    const double ratio = std::min(1.0, static_cast<double>(rate) / format.rate) * PASS;
    this->reach = ZERO_CROSSINGS / ratio;
}

quint64 NWaveReader::GetCount(quint64 count, quint32 oldRate, quint32 rate)
{
    return oldRate == rate ? count : static_cast<quint64>(std::ceil(static_cast<double>(count) * rate / oldRate));
}

unsigned NWaveReader::GetChannels() const
{
    return this->channels;
}

std::vector<float> NWaveReader::Read(size_t count)
{
    std::vector<float> samples = this->format.rate == this->rate ? ReadPlain(count) : Resample(count);
    return samples;
}

void NWaveReader::MakeMix(quint32 speakers)
{
    constexpr float HALF_ROOT = 0.70710678F;
    constexpr quint32 LEFT = NSoundSpeakers::FRONT_LEFT | NSoundSpeakers::FRONT_LEFT_CENTER;
    constexpr quint32 RIGHT = NSoundSpeakers::FRONT_RIGHT | NSoundSpeakers::FRONT_RIGHT_CENTER;
    constexpr quint32 LEFT_BEHIND = NSoundSpeakers::BACK_LEFT | NSoundSpeakers::SIDE_LEFT;
    constexpr quint32 RIGHT_BEHIND = NSoundSpeakers::BACK_RIGHT | NSoundSpeakers::SIDE_RIGHT;
    std::array<float, 2> sums{};
    quint32 left = speakers;
    for(unsigned channel = 0; channel < this->format.channels; channel++)
    {
        const quint32 speaker = left & (~left + 1);
        left -= speaker;
        std::array<float, 2> shares{ HALF_ROOT, HALF_ROOT };
        if(speaker == NSoundSpeakers::DEEP)
        {
            shares = { 0, 0 };
        }
        else if((speaker & (LEFT | LEFT_BEHIND)) != 0)
        {
            shares = { (speaker & LEFT) != 0 ? 1 : HALF_ROOT, 0 };
        }
        else if((speaker & (RIGHT | RIGHT_BEHIND)) != 0)
        {
            shares = { 0, (speaker & RIGHT) != 0 ? 1 : HALF_ROOT };
        }
        sums[0] += shares[0];
        sums[1] += shares[1];
        this->mix.push_back(shares);
    }
    const float highest = std::max({ sums[0], sums[1], 1.0F });
    for(std::array<float, 2>& shares : this->mix)
    {
        shares[0] /= highest;
        shares[1] /= highest;
    }
}

std::vector<float> NWaveReader::ReadPlain(size_t count)
{
    const NSampleReader::NSamples samples = this->reader.Read(count);
    const float scale = std::ldexp(1.0F, 1 - static_cast<int>(this->format.GetSampleSize() * 8));
    std::vector<float> values(samples.size());
    std::ranges::transform(samples, values.begin(), [this, scale](qint32 sample)
                           {
                               constexpr float MAX = 16; // Some programs write more than 1, and damaged files have anything.
                               const float value = this->format.isFloat ? std::bit_cast<float>(sample) : static_cast<float>(sample) * scale;
                               return std::isfinite(value) ? std::clamp(value, -MAX, MAX) : 0.0F;
                           });
    if(this->mix.empty())
    {
        return values;
    }
    std::vector<float> mixed(values.size() / this->format.channels * 2);
    for(size_t index = 0; index < mixed.size() / 2; index++)
    {
        for(size_t channel = 0; channel < this->mix.size(); channel++)
        {
            const float value = values[index * this->mix.size() + channel];
            mixed[index * 2] += value * this->mix[channel][0];
            mixed[index * 2 + 1] += value * this->mix[channel][1];
        }
    }
    return mixed;
}

std::vector<float> NWaveReader::Resample(size_t count)
{
    const std::vector<float>& filter = GetFilter();
    const double step = static_cast<double>(this->format.rate) / this->rate;
    const double scale = ZERO_CROSSINGS / this->reach; // the limit as a part of the old highest tone
    const qint64 needed = static_cast<qint64>(std::ceil(static_cast<double>(this->position + count) * step + this->reach)) + 1;
    const qint64 loaded = this->waitingStart + static_cast<qint64>(this->waiting.size() / this->channels);
    if(!this->isAtEnd && needed > loaded)
    {
        const size_t wanted = static_cast<size_t>(needed - loaded);
        const std::vector<float> more = ReadPlain(wanted);
        this->oldCount += more.size() / this->channels;
        this->isAtEnd = more.size() < wanted * this->channels;
        this->waiting.insert(this->waiting.end(), more.begin(), more.end());
    }
    const qint64 end = this->waitingStart + static_cast<qint64>(this->waiting.size() / this->channels);
    const quint64 total = this->isAtEnd ? GetCount(this->oldCount, this->format.rate, this->rate) : std::numeric_limits<quint64>::max();
    const size_t made = static_cast<size_t>(std::min<quint64>(count, total - std::min(total, this->position)));
    std::vector<float> out(made * this->channels);
    std::vector<float> weights;
    for(size_t index = 0; index < made; index++, this->position++)
    {
        const double place = static_cast<double>(this->position) * step;
        const qint64 first = std::max(this->waitingStart, static_cast<qint64>(std::ceil(place - this->reach)));
        const qint64 last = std::min(end - 1, static_cast<qint64>(std::floor(place + this->reach)));
        weights.resize(static_cast<size_t>(std::max<qint64>(0, last - first + 1)));
        for(size_t old = 0; old < weights.size(); old++)
        {
            const double distance = std::abs(static_cast<double>(first + static_cast<qint64>(old)) - place) * scale * STEPS;
            const size_t entry = static_cast<size_t>(distance);
            const float part = static_cast<float>(distance - static_cast<double>(entry));
            weights[old] = entry + 1 < filter.size() ? static_cast<float>(scale) * (filter[entry] + (filter[entry + 1] - filter[entry]) * part) : 0;
        }
        const float* const samples = this->waiting.data() + static_cast<size_t>(first - this->waitingStart) * this->channels;
        for(unsigned channel = 0; channel < this->channels; channel++)
        {
            float sum = 0;
            for(size_t old = 0; old < weights.size(); old++)
            {
                sum += weights[old] * samples[old * this->channels + channel];
            }
            out[index * this->channels + channel] = sum;
        }
    }
    const qint64 unused = std::clamp(static_cast<qint64>(std::floor(static_cast<double>(this->position) * step - this->reach)) - 1, this->waitingStart, end);
    this->waiting.erase(this->waiting.begin(), this->waiting.begin() + static_cast<ptrdiff_t>((unused - this->waitingStart) * this->channels));
    this->waitingStart = unused;
    return out;
}

}
