#pragma once

#include "NByteParser.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// What the packing and the unpacking of WavPack have in common

// Many numbers are stored as logarithms with 8 bits behind the point.
class NWavpackPower final
{
public:
    NWavpackPower() = delete;

    [[nodiscard]] static qint32 Get(int logarithm);
    [[nodiscard]] static int GetLogarithm(quint32 value);
};

// Three levels that say how large the numbers of one channel usually are
struct NWavpackMedians
{
    std::array<quint32, 3> values{}; // of the numbers, and of those above the ones before. In 1/16

    [[nodiscard]] bool IsQuiet() const
    {
        return this->values[0] < 2;
    }

    [[nodiscard]] quint32 Get(size_t place) const
    {
        return (this->values[place] >> 4) + 1;
    }

    // The higher ones change faster.
    void Raise(size_t place)
    {
        const quint32 speed = 128U >> place;
        this->values[place] += (this->values[place] + speed) / speed * 5;
    }

    void Lower(size_t place)
    {
        const quint32 speed = 128U >> place;
        this->values[place] -= (this->values[place] + speed - 2) / speed * 2;
    }
};

// Predicts the samples from earlier ones, or from the other channel.
class NWavpackPrediction final
{
public:
    static constexpr int LAST_TERM = 8; // how far back a single sample can be
    static constexpr int LINE = 17;     // two samples continue as a line
    static constexpr int FLAT_LINE = 18;
    static constexpr int FIRST_CROSS = -3; // the terms for the other channel

    // Throws DAMAGED for an unknown term.
    NWavpackPrediction(int term, int step);

    void ReadWeights(NByteParser& parser, size_t channelCount);
    void ReadPast(NByteParser& parser, size_t channelCount);
    // The bytes for ReadWeights. The weights become what they say.
    [[nodiscard]] QByteArray StoreWeights(size_t channelCount);
    void ForgetPast();

    // Turns the errors of the prediction into samples.
    void Unpack(std::span<qint32> samples, size_t channelCount);
    // The opposite
    void Pack(std::span<qint32> samples, size_t channelCount);

private:
    template <bool IS_PACKING>
    void Process(std::span<qint32> samples, size_t channelCount);
    template <bool IS_PACKING>
    void ProcessChannel(std::span<qint32> samples, size_t channel, size_t channelCount);
    template <bool IS_PACKING>
    void ProcessCross(std::span<qint32> samples);
    // Changes the number, and returns the sample.
    template <bool IS_PACKING>
    [[nodiscard]] qint32 ConvertCross(qint32& number, qint32 source, size_t channel);

    int term;
    int step;
    std::array<int, 2> weights{};
    std::array<std::array<qint32, 8>, 2> past{}; // of each channel
};

}
