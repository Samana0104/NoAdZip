#include "NAceSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 ZERO_CODES = 32; // symbols for runs of zeros
constexpr quint32 MODE_SYMBOL = 256 + ZERO_CODES;
constexpr size_t SYMBOLS = MODE_SYMBOL + 1;
constexpr unsigned MAX_CODE_BITS = 10;
constexpr unsigned BLOCK_SIZE_BITS = 15;
constexpr int LOUD_AVERAGE = 40;

// Number of bits in the size of a difference
int GetCost(int difference)
{
    const int size = std::abs(static_cast<int>(static_cast<qint8>(difference)));
    const int width = std::bit_width(static_cast<unsigned>(size));
    return width;
}

}

NAceSound::NAceSound(NAceModeKind kind)
{
    switch(kind)
    {
    case NAceModeKind::SOUND_16:
        this->pattern = { 0, 1, 0, 1 };
        this->channelCount = 2;
        break;
    case NAceModeKind::SOUND_32A:
        this->pattern = { 0, 1, 0, 2 };
        this->channelCount = 3;
        break;
    case NAceModeKind::SOUND_32B:
        this->pattern = { 1, 0, 2, 0 };
        this->channelCount = 3;
        break;
    default:
        break;
    }
}

void NAceSound::Restart()
{
    this->step = 0;
}

int NAceSound::NChannel::Guess() const
{
    int sum = this->lastSample * 8;
    for(size_t index = 0; index < this->weights.size(); index++)
    {
        sum += this->weights[index] * this->differences[index];
    }
    return static_cast<quint8>(sum >> 3);
}

void NAceSound::NChannel::AdjustWeights()
{
    // The smallest error decides. The errors come in pairs: how it would be with a higher or a lower weight.
    constexpr int MAX_ERROR = 0xFFFF;
    constexpr int MAX_WEIGHT = 16;
    int smallest = MAX_ERROR;
    size_t best = this->errors.size() - 1;
    for(size_t index = this->errors.size(); index > 0; index--)
    {
        if(this->errors[index - 1] <= smallest)
        {
            smallest = this->errors[index - 1];
            best = index - 1;
        }
    }
    this->errors.fill(0);
    if(best < this->errors.size() - 1)
    {
        int& weight = this->weights[best / 2];
        if(best % 2 == 0)
        {
            weight -= weight >= -MAX_WEIGHT ? 1 : 0;
        }
        else
        {
            weight += weight <= MAX_WEIGHT ? 1 : 0;
        }
    }
}

void NAceSound::NChannel::Learn(int sample)
{
    constexpr quint32 WEIGHT_PERIOD = 32;
    constexpr quint32 COST_PERIOD = 256;
    this->byteCount++;
    const int miss = static_cast<qint8>(Guess() - sample);
    const int scaled = miss * 8;
    for(size_t index = 0; index < this->differences.size(); index++)
    {
        this->errors[index * 2] += std::abs(scaled - this->differences[index]);
        this->errors[index * 2 + 1] += std::abs(scaled + this->differences[index]);
    }
    this->errors.back() += std::abs(scaled);

    const int difference = static_cast<qint8>(sample - this->lastSample);
    this->costs[0] += GetCost(miss);
    this->costs[1] += GetCost(difference);
    this->lastSample = sample;
    if(this->byteCount % WEIGHT_PERIOD == 0)
    {
        AdjustWeights();
        if(this->byteCount % COST_PERIOD == 0)
        {
            for(size_t index = 0; index < this->costs.size(); index++)
            {
                this->costs[index] -= this->oldCosts[index];
                this->oldCosts[index] = this->costs[index];
            }
        }
    }
    this->differences = { difference, difference - this->differences[0], this->differences[1], this->differences[2] };
}

quint32 NAceSound::ReadSymbol(NMsbBitReader& reader, size_t channel)
{
    if(this->blockLeft == 0)
    {
        for(size_t index = 0; index < this->channelCount * MODELS; index++)
        {
            this->codes[index].Read(reader, MAX_CODE_BITS, SYMBOLS);
        }
        this->blockLeft = reader.Read(BLOCK_SIZE_BITS);
        if(this->blockLeft == 0)
        {
            ThrowDamaged();
        }
    }
    this->blockLeft--;
    const NChannel& current = this->channels[channel];
    size_t model = current.isLoud ? 1 : 0;
    if(current.state == NState::AFTER_ZEROS)
    {
        model = 2;
    }
    reader.Fill();
    const quint32 symbol = this->codes[channel * MODELS + model].Decode(reader);
    return symbol;
}

std::optional<quint32> NAceSound::ReadDifference(NMsbBitReader& reader, size_t channel)
{
    NChannel& current = this->channels[channel];
    quint32 value = 0;
    if(current.state != NState::ZEROS)
    {
        const quint32 symbol = ReadSymbol(reader, channel);
        if(symbol >= MODE_SYMBOL)
        {
            return std::nullopt;
        }
        if(current.state == NState::AFTER_ZEROS)
        {
            value = symbol;
            current.state = NState::NORMAL;
        }
        else if(symbol >= ZERO_CODES)
        {
            value = symbol - ZERO_CODES;
            current.average = (current.average * 7 >> 3) + static_cast<int>(value);
            current.isLoud = current.average > LOUD_AVERAGE;
        }
        else
        {
            current.state = NState::ZEROS;
            current.zerosLeft = symbol;
        }
    }
    if(current.state == NState::ZEROS)
    {
        if(current.zerosLeft == 0)
        {
            current.state = NState::AFTER_ZEROS;
        }
        else
        {
            current.zerosLeft--;
        }
    }
    return (value & 1) != 0 ? 255 - (value >> 1) : value >> 1;
}

std::optional<NAceMode> NAceSound::Decode(NMsbBitReader& reader, std::vector<quint8>& out, size_t count)
{
    std::optional<NAceMode> next;
    for(size_t index = 0; index < count && !next; index++)
    {
        const size_t channelIndex = this->pattern[this->step];
        NChannel& channel = this->channels[channelIndex];
        const std::optional<quint32> difference = ReadDifference(reader, channelIndex);
        if(difference)
        {
            const int guess = channel.costs[0] > channel.costs[1] ? channel.lastSample : channel.Guess();
            const auto sample = static_cast<quint8>(static_cast<int>(*difference) + guess);
            out.push_back(sample);
            channel.Learn(static_cast<qint8>(sample));
            this->step = (this->step + 1) % STEPS;
        }
        else
        {
            next = NAceMode::Read(reader);
        }
    }
    return next;
}

}
