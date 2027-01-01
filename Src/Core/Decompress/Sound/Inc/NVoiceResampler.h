#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Gives a voice the rate 48000. The lowest rates come later than the others, so that all of them have the same delay.
class NVoiceResampler final
{
public:
    void SetRate(quint32 rate);
    // samples: whole milliseconds
    void Add(std::span<const qint16> samples, std::vector<float>& out);

private:
    static constexpr size_t FILTER_SIZE = 8;

    void Double(std::span<const qint16> samples, std::vector<qint16>& out);
    void AddPart(std::span<const qint16> samples, std::vector<float>& out);

    quint32 rate = 0;
    std::vector<qint16> late; // samples that come with the next ones
    std::array<std::array<qint32, 3>, 2> states{};
    std::array<qint16, FILTER_SIZE> last{}; // with twice the rate
};

}
