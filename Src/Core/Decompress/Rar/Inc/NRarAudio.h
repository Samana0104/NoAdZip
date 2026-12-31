#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Predicts the next sample of a sound from the ones before it. INPUTS is the number of differences that it looks at.
// Every 32 samples it moves the weight that would have helped most.
template <size_t INPUTS>
class NRarAudio final
{
public:
    // Returns the sample. inputs[0] is the last difference; the caller fills the other inputs that do not come from history.
    [[nodiscard]] quint8 Decode(quint8 packed, const std::array<int, INPUTS>& inputs)
    {
        int sum = 8 * this->lastSample;
        for(size_t index = 0; index < INPUTS; index++)
        {
            sum += this->weights[index] * inputs[index];
        }
        const quint8 sample = static_cast<quint8>((sum >> 3) - packed);
        const int error = static_cast<qint8>(packed) * 8;
        this->errors[0] += static_cast<quint32>(std::abs(error));
        for(size_t index = 0; index < INPUTS; index++)
        {
            this->errors[2 * index + 1] += static_cast<quint32>(std::abs(error - inputs[index]));
            this->errors[2 * index + 2] += static_cast<quint32>(std::abs(error + inputs[index]));
        }
        this->lastDelta = static_cast<qint8>(sample - this->lastSample);
        this->lastSample = sample;
        return sample;
    }

    void Adapt()
    {
        constexpr int MAX_WEIGHT = 16;
        const size_t best = static_cast<size_t>(std::ranges::min_element(this->errors) - this->errors.begin());
        this->errors.fill(0);
        if(best > 0)
        {
            int& weight = this->weights[(best - 1) / 2];
            if(best % 2 != 0)
            {
                weight -= weight >= -MAX_WEIGHT ? 1 : 0;
            }
            else
            {
                weight += weight < MAX_WEIGHT ? 1 : 0;
            }
        }
    }

    // Moves the differences one step into the past.
    void Shift()
    {
        this->history[3] = this->history[2];
        this->history[2] = this->history[1];
        this->history[1] = this->lastDelta - this->history[0];
        this->history[0] = this->lastDelta;
    }

    std::array<int, 4> history{};
    int lastDelta = 0;

private:
    int lastSample = 0;
    std::array<int, INPUTS> weights{};
    std::array<quint32, 2 * INPUTS + 1> errors{};
};

}
