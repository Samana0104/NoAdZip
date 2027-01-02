#include "NAdxPacker.h"

#include <QtEndian>

namespace NoAdZip
{

NAdxPacker::NAdxPacker(unsigned channels, quint32 rate)
    : channels(channels)
    , guess(NAdxDecoder::MakeGuess(CUTOFF, rate))
    , last(channels)
{
}

quint64 NAdxPacker::Write(const std::array<int, COUNT>& samples, int size, NLast& state, std::span<quint8> out) const
{
    constexpr int LOWEST = -8;
    constexpr int HIGHEST = 7;
    quint64 distance = 0;
    std::ranges::fill(out, quint8{ 0 });
    qToBigEndian(static_cast<quint16>(size - 1), out.data());
    for(size_t index = 0; index < COUNT; index++)
    {
        const int guessed = (this->guess.first * state.first + this->guess.second * state.second) >> NAdxDecoder::GUESS_BITS;
        const int difference = samples[index] - guessed;
        const int code = std::clamp((difference + (difference < 0 ? -size / 2 : size / 2)) / size, LOWEST, HIGHEST);
        const int sample = std::clamp<int>(code * size + guessed, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
        const qint64 error = qint64{ sample } - samples[index];
        distance += static_cast<quint64>(error * error);
        state = { sample, state.first };
        out[NAdxDecoder::HEAD_SIZE + index / 2] |= static_cast<quint8>((code & 0xF) << (index % 2 == 0 ? 4 : 0));
    }
    return distance;
}

std::vector<quint8> NAdxPacker::Pack(std::span<const qint16> samples)
{
    constexpr int MAX_SIZE = 0x1000;
    constexpr int STEP_LIMIT = 7;
    // The best size is mostly a bit below the one that reaches the largest difference.
    constexpr std::array<int, 6> TRIES{ 8, 7, 6, 5, 9, 11 };
    constexpr int TRY_UNIT = 8;
    std::vector<quint8> block(PART_SIZE * this->channels);
    for(unsigned channel = 0; channel < this->channels; channel++)
    {
        std::array<int, COUNT> part{};
        for(size_t index = 0; index < COUNT && index * this->channels + channel < samples.size(); index++)
        {
            part[index] = samples[index * this->channels + channel];
        }
        int largest = 0;
        NLast before = this->last[channel];
        for(const int sample : part)
        {
            const int guessed = (this->guess.first * before.first + this->guess.second * before.second) >> NAdxDecoder::GUESS_BITS;
            largest = std::max(largest, std::abs(sample - guessed));
            before = { sample, before.first };
        }
        const int usual = (largest + STEP_LIMIT - 1) / STEP_LIMIT;
        quint64 best = std::numeric_limits<quint64>::max();
        NLast after;
        std::array<quint8, PART_SIZE> bytes{};
        for(const int parts : TRIES)
        {
            NLast state = this->last[channel];
            const quint64 distance = Write(part, std::clamp(usual * parts / TRY_UNIT, 1, MAX_SIZE), state, bytes);
            if(distance < best)
            {
                best = distance;
                after = state;
                std::ranges::copy(bytes, block.begin() + static_cast<ptrdiff_t>(channel * PART_SIZE));
            }
        }
        this->last[channel] = after;
    }
    return block;
}

}
