#include "NFmodDecoder.h"

#include <QtEndian>

namespace NoAdZip
{

NFmodDecoder::NFmodDecoder(unsigned channels)
    : channels(channels)
{
}

void NFmodDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr size_t RUN_COUNT = 8;
    constexpr size_t RUN_SIZE = COUNT / RUN_COUNT;
    constexpr size_t HEAD_SIZE = 12;
    constexpr size_t LAST_SAMPLES = 8; // the two samples in front of the block
    constexpr int SHIFT = 6;
    constexpr int TOP_BITS = 28;
    constexpr int LOWEST_SHIFT = 22;
    // How much of the last two samples goes into the guess
    constexpr std::array<std::pair<int, int>, 7> GUESSES{ { { 0, 0 }, { 60, 0 }, { 122, 60 }, { 115, 52 }, { 98, 55 }, { 0, 0 }, { 0, 0 } } };
    const size_t start = out.size();
    out.resize(start + size_t{ COUNT } * this->channels);
    for(unsigned channel = 0; channel < this->channels && packet.size() >= (channel + 1) * PART_SIZE; channel++)
    {
        const std::span<const quint8> part = packet.subspan(channel * PART_SIZE, PART_SIZE);
        const quint32 guesses = qFromLittleEndian<quint32>(part.data());
        const quint32 shifts = qFromLittleEndian<quint32>(part.data() + sizeof(quint32));
        int last = qFromLittleEndian<qint16>(part.data() + LAST_SAMPLES);
        int older = qFromLittleEndian<qint16>(part.data() + LAST_SAMPLES + sizeof(qint16));
        for(size_t number = 0; number < COUNT; number++)
        {
            const size_t run = number / RUN_SIZE;
            const auto& [lastPart, olderPart] = GUESSES[(guesses >> run * 4 & 0xF) % GUESSES.size()];
            const int shift = LOWEST_SHIFT - static_cast<int>(shifts >> run * 4 & 0xF);
            const quint32 code = part[HEAD_SIZE + number / 2] >> (number % 2 * 4) & 0xF;
            const int difference = static_cast<qint32>(code << TOP_BITS) >> shift;
            const int sample = std::clamp<int>((difference - older * olderPart + last * lastPart) >> SHIFT, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
            older = last;
            last = sample;
            out[start + number * this->channels + channel] = sample;
        }
    }
}

}
