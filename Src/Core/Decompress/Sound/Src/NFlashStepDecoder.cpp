#include "NFlashStepDecoder.h"

#include "NMemorySource.h"
#include "NMsbBitReader.h"
#include "NStepDecoder.h"

namespace NoAdZip
{

NSampleSource::NSamples NFlashStepDecoder::Unpack(const QByteArray& data, unsigned channels, size_t count)
{
    // How the size of the steps changes after a code, for codes with 2 to 5 bits
    constexpr std::array<std::array<int, 16>, 4> CHANGES{ {
        { -1, 2 },
        { -1, -1, 2, 4 },
        { -1, -1, -1, -1, 2, 4, 6, 8 },
        { -1, -1, -1, -1, -1, -1, -1, -1, 1, 2, 4, 6, 8, 10, 13, 16 },
    } };
    constexpr size_t BLOCK_COUNT = 4096; // samples until the next one that is stored as it is
    constexpr unsigned SAMPLE_BITS = 16;
    constexpr unsigned STEP_BITS = 6;
    constexpr unsigned MIN_CODE_BITS = 2;
    NInputBuffer input(std::make_unique<NMemorySource>(data));
    NMsbBitReader bits(input);
    const unsigned kind = bits.Read(MIN_CODE_BITS);
    const unsigned codeBits = kind + MIN_CODE_BITS;
    const quint32 sign = 1U << (codeBits - 1);
    std::vector<int> samples(channels);
    std::vector<int> steps(channels);
    NSampleSource::NSamples out;
    for(size_t index = 0; index < count; index++)
    {
        if(index % BLOCK_COUNT == 0)
        {
            bits.CheckEnd();
        }
        for(unsigned channel = 0; channel < channels; channel++)
        {
            if(index % BLOCK_COUNT == 0)
            {
                samples[channel] = static_cast<qint16>(bits.Read(SAMPLE_BITS));
                steps[channel] = static_cast<int>(bits.Read(STEP_BITS));
            }
            else
            {
                const quint32 code = bits.Read(codeBits);
                int step = NStepDecoder::GetStep(steps[channel]);
                int change = 0;
                for(quint32 bit = sign >> 1; bit != 0; bit >>= 1)
                {
                    change += (code & bit) != 0 ? step : 0;
                    step >>= 1;
                }
                change += step;
                samples[channel] = std::clamp<int>(samples[channel] + ((code & sign) != 0 ? -change : change), std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
                steps[channel] = std::clamp(steps[channel] + CHANGES[kind][code & (sign - 1)], 0, NStepDecoder::LAST_STEP);
            }
            out.push_back(samples[channel]);
        }
    }
    return out;
}

}
