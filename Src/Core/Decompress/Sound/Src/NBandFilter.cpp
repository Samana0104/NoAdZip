#include "NBandFilter.h"

#include "NBandTables.h"
#include "NCosineTransform.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HALF_COUNT = 5; // halves of the window that are added up

// The same as a cosine transform, but with sines. in is changed.
void RunSine(const NCosineTransform& transform, std::span<float> in, std::span<float> out)
{
    std::ranges::reverse(in);
    transform.Run(in, out);
    for(size_t index = 1; index < out.size(); index += 2)
    {
        out[index] = -out[index];
    }
}

}

void NBandFilter::NSplitter::Run(std::span<const float> sound, NLowBands& bands)
{
    constexpr size_t BLOCK_SIZE = LOW_COUNT * 2;
    static const NCosineTransform TRANSFORM(LOW_COUNT);
    static const std::array<NComplex, LOW_COUNT> TURNS = []
    {
        std::array<NComplex, LOW_COUNT> turns;
        for(size_t band = 0; band < LOW_COUNT; band++)
        {
            turns[band] = std::polar(2.0F, -std::numbers::pi_v<float> * 0.75F * (static_cast<float>(band) + 0.5F) / static_cast<float>(LOW_COUNT));
        }
        return turns;
    }();
    const std::span<const float> window = NBandTables::GetWindow();
    std::copy(this->samples.end() - REST_SIZE, this->samples.end(), this->samples.begin());
    std::copy(sound.begin(), sound.end(), this->samples.begin() + REST_SIZE);
    for(size_t step = 0; step < STEP_COUNT; step++)
    {
        const float* const last = this->samples.data() + REST_SIZE + step * LOW_COUNT + LOW_COUNT - 1;
        std::array<float, BLOCK_SIZE> block{};
        for(size_t half = 0; half < HALF_COUNT; half++)
        {
            for(size_t index = 0; index < BLOCK_SIZE; index++)
            {
                const size_t place = half * BLOCK_SIZE + index;
                block[index] += *(last - place) * window[place * 2];
            }
        }
        std::array<float, LOW_COUNT> even{};
        std::array<float, LOW_COUNT> odd{};
        for(size_t index = 0; index < LOW_COUNT; index++)
        {
            even[index] = block[index] - block[BLOCK_SIZE - 1 - index];
            odd[index] = block[index] + block[BLOCK_SIZE - 1 - index];
        }
        std::array<float, LOW_COUNT> real{};
        std::array<float, LOW_COUNT> imaginary{};
        TRANSFORM.Run(even, real);
        RunSine(TRANSFORM, odd, imaginary);
        for(size_t band = 0; band < LOW_COUNT; band++)
        {
            const NComplex turn = TURNS[band];
            bands[step][band] = { real[band] * turn.real() - imaginary[band] * turn.imag(), real[band] * turn.imag() + imaginary[band] * turn.real() };
        }
    }
}

NBandFilter::NJoiner::NJoiner(size_t bandCount)
    : bandCount(bandCount)
    , waves((REST_COUNT + STEP_COUNT) * bandCount * 2)
{
    // With fewer bands, the middle of the window is between two samples.
    constexpr float SHIFT = 0.25F;
    for(size_t band = 0; band < bandCount; band++)
    {
        const float shift = bandCount < BAND_COUNT ? SHIFT : 0;
        this->turns.push_back(std::polar(1.0F / BAND_COUNT, -std::numbers::pi_v<float> * shift * (static_cast<float>(band) + 0.5F) / static_cast<float>(bandCount)));
    }
}

void NBandFilter::NJoiner::Run(const NBands& bands, std::vector<float>& sound)
{
    static const NCosineTransform WHOLE(BAND_COUNT);
    static const NCosineTransform HALF(BAND_COUNT / 2);
    const size_t count = this->bandCount;
    const size_t waveSize = count * 2;
    const size_t windowStep = BAND_COUNT / count;
    const NCosineTransform& transform = count == BAND_COUNT ? WHOLE : HALF;
    const std::span<const float> window = NBandTables::GetWindow();
    std::copy(this->waves.end() - static_cast<qptrdiff>(REST_COUNT * waveSize), this->waves.end(), this->waves.begin());
    sound.assign(STEP_COUNT * count, 0);
    for(size_t step = 0; step < STEP_COUNT; step++)
    {
        std::array<float, BAND_COUNT> real{};
        std::array<float, BAND_COUNT> imaginary{};
        for(size_t band = 0; band < count; band++)
        {
            const NComplex value = bands[step][band] * this->turns[band];
            real[band] = value.real();
            imaginary[band] = value.imag();
        }
        std::array<float, BAND_COUNT> even{};
        std::array<float, BAND_COUNT> odd{};
        transform.Run(std::span(real).first(count), std::span(even).first(count));
        RunSine(transform, std::span(imaginary).first(count), std::span(odd).first(count));
        float* const wave = this->waves.data() + (REST_COUNT + step) * waveSize;
        for(size_t index = 0; index < count; index++)
        {
            wave[index] = odd[index] - even[index];
            wave[waveSize - 1 - index] = even[index] + odd[index];
        }
        float* const out = sound.data() + step * count;
        for(size_t half = 0; half < HALF_COUNT; half++)
        {
            const float* const near = wave - half * 2 * waveSize;
            const float* const far = near - count; // the upper half of the step before
            const float* const nearWindow = window.data() + half * BAND_COUNT * 2;
            const float* const farWindow = nearWindow + BAND_COUNT;
            for(size_t index = 0; index < count; index++)
            {
                out[index] += near[index] * nearWindow[index * windowStep] + far[index] * farWindow[index * windowStep];
            }
        }
    }
}

}
