#include "NStepDecoder.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr size_t HEAD_SIZE = 4;

// Each one is about a tenth larger than the one before it.
constexpr std::array<int, 89> STEPS{ 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };

}

NStepDecoder::NStepDecoder(unsigned channels, size_t run)
    : channels(channels)
    , run(run)
{
}

int NStepDecoder::GetStep(int index)
{
    static_assert(STEPS.size() == LAST_STEP + 1);
    return STEPS[static_cast<size_t>(index)];
}

void NStepDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr std::array<int, 8> CHANGES{ -1, -1, -1, -1, 2, 4, 6, 8 };
    constexpr int SIGN = 8;
    const size_t start = out.size();
    out.resize(start + size_t{ COUNT } * this->channels);
    if(packet.size() < PART_SIZE * this->channels)
    {
        return;
    }
    for(unsigned channel = 0; channel < this->channels; channel++)
    {
        std::array<quint8, PART_SIZE> part{};
        for(size_t index = 0; index < part.size(); index++)
        {
            part[index] = packet[(index / this->run * this->channels + channel) * this->run + index % this->run];
        }
        int sample = qFromLittleEndian<qint16>(part.data());
        int step = std::min<int>(part[2], LAST_STEP);
        out[start + channel] = sample;
        for(size_t number = 1; number < COUNT; number++) // The last 4 bits are not used.
        {
            const int code = part[HEAD_SIZE + (number - 1) / 2] >> ((number - 1) % 2 * 4) & 0xF;
            const int size = STEPS[static_cast<size_t>(step)];
            const int change = (size >> 3) + ((code & 1) != 0 ? size >> 2 : 0) + ((code & 2) != 0 ? size >> 1 : 0) + ((code & 4) != 0 ? size : 0);
            sample = std::clamp<int>(sample + ((code & SIGN) != 0 ? -change : change), std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
            step = std::clamp(step + CHANGES[static_cast<size_t>(code & (SIGN - 1))], 0, LAST_STEP);
            out[start + number * this->channels + channel] = sample;
        }
    }
}

}
