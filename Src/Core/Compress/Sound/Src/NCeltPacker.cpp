#include "NCeltPacker.h"

#include "NCeltChoices.h"
#include "NCeltDecoder.h"
#include "NCeltShapes.h"
#include "NCosineTransform.h"
#include "NOpusWriter.h"

namespace NoAdZip
{

namespace
{

using NChoices = NCeltChoices;

constexpr int FINE = NOpusCoder::FINE;
constexpr size_t BAND_COUNT = NCeltBudget::BAND_COUNT;
constexpr unsigned SIZE_POWER = NChoices::SIZE_POWER;
constexpr size_t MAX_SIZE = 1275; // bytes
constexpr float FULL_SIZE = 32768;
constexpr int FRAMES = 50; // in a second

}

NCeltPacker::NCeltPacker(size_t channels, int bitrate)
    : channels(channels)
    , bitrate(bitrate)
    , bareRate(bitrate)
{
}

std::vector<quint8> NCeltPacker::Pack(const std::array<std::vector<float>, 2>& sound)
{
    // High tones become louder, because they are mostly quiet.
    constexpr float PART = 0.8500061035F;
    NSpectra filtered;
    bool isSilent = true;
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        const std::vector<float>& samples = sound[channel];
        for(size_t index = BEFORE; index < samples.size(); index++)
        {
            filtered[channel].push_back((samples[index] - PART * samples[index - 1]) * FULL_SIZE);
            isSilent = isSilent && samples[index] == 0;
        }
    }
    NCeltBudget::NFrame frame;
    frame.sizePower = SIZE_POWER;
    frame.channels = static_cast<int>(this->channels);
    constexpr unsigned SILENCE_POWER = 15;
    if(isSilent)
    {
        NOpusWriter coder(2);
        coder.CodeFlag(true, SILENCE_POWER);
        for(size_t channel = 0; channel < this->levels.values.size(); channel++)
        {
            this->levels.values[channel].fill(NCeltLevels::SILENCE);
        }
        std::vector<quint8> silent = coder.Finish();
        return silent;
    }

    NOpusWriter coder(MAX_SIZE);
    coder.CodeFlag(false, SILENCE_POWER);
    coder.CodeFlag(false, 1); // no echo
    NChoices::NAttack attack = NChoices::FindAttack(filtered, this->channels);
    NSpectrum spectrum = MakeSpectrum(filtered, false);
    NValues longLevels = spectrum.levels;
    if(!attack.isSudden && !this->isFirst && NChoices::HasJump(spectrum.levels, this->levels.values, this->channels))
    {
        constexpr float WEAK = 0.2F;
        attack.isSudden = true;
        attack.strength = WEAK;
    }
    if(attack.isSudden)
    {
        spectrum = MakeSpectrum(filtered, true);
        for(std::array<float, BAND_COUNT>& channelLevels : longLevels)
        {
            for(float& level : channelLevels)
            {
                level += static_cast<float>(SIZE_POWER) / 2;
            }
        }
    }
    const float loudness = FindLoudness(spectrum.levels, attack.isSudden);
    const int bytes = this->bitrate / FRAMES / 8;
    const NChoices::NShapes shapes{ spectrum.values[0], spectrum.values[1] };
    coder.CodeFlag(attack.isSudden, 3);
    const NChoices::NBoosts boosts = NChoices::FindBoosts(spectrum.levels, longLevels, this->channels, bytes);
    constexpr int FEW_BYTES = 15;
    NChoices::NResolutions resolutions;
    if(bytes >= FEW_BYTES * frame.channels)
    {
        resolutions = NChoices::FindResolutions(shapes[attack.channel], attack.isSudden, attack.strength, boosts.importance, bytes);
    }
    else
    {
        resolutions.isChanged.fill(attack.isSudden);
    }
    const NCeltLevels::NWish levelWish{ AddLastErrors(spectrum.levels) };
    CodeLevels(coder, levelWish);

    NCeltBands::NFrame bandFrame;
    static_cast<NCeltBudget::NFrame&>(bandFrame) = frame;
    bandFrame.blockCount = attack.isSudden ? NChoices::BLOCK_COUNT : 1;
    NCeltBands::CodeResolutions(coder, frame, attack.isSudden, resolutions.isChanged, resolutions.isOther, bandFrame.resolutions);
    static constexpr std::array<quint8, 4> SPREADS{ 25, 23, 2, 0 };
    this->spread = attack.isSudden ? NCeltBands::NSpread::NORMAL : NChoices::FindSpread(shapes, boosts.weights, this->spread, this->spreadAverage);
    bandFrame.spread = this->spread;
    coder.CodeSymbol(static_cast<size_t>(this->spread), SPREADS, 5);

    const NCeltBudget::NValues limits = NCeltBudget::GetLimits(frame);
    int total = static_cast<int>(MAX_SIZE) * 8 * FINE;
    const int before = total;
    const NCeltBudget::NValues usedBoosts = NCeltBudget::CodeBoosts(coder, frame, limits, boosts.steps, total);
    const int boostBits = before - total;
    NCeltBudget::NWish wish;
    if(this->channels == 2)
    {
        this->intensity = NChoices::FindIntensity(this->bareRate, this->intensity);
        wish.isDual = NChoices::IsDual(shapes);
    }
    wish.intensity = this->intensity;
    wish.lastEnd = this->lastEnd;
    static constexpr std::array<quint8, 11> SLOPES{ 126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0 };
    const int slope = NChoices::FindSlope(shapes, spectrum.levels, this->intensity, attack.strength, this->bareRate, this->saving);
    coder.CodeSymbol(static_cast<size_t>(slope), SLOPES, 7);

    // The size of the packet is known now. The rest has to fit into it.
    const int position = coder.GetFinePosition();
    const int least = (position + boostBits + 8 * FINE - 1) / (8 * FINE) + 2;
    const int wanted = (FindSize(boosts.bits, boosts.depth, attack.strength, loudness) + position + 4 * FINE) / (8 * FINE);
    const int size = std::clamp(wanted, least, static_cast<int>(MAX_SIZE));
    coder.Shrink(static_cast<size_t>(size));
    const int end = size * 8 * FINE;
    int bits = end - position - 1;
    const int fillBits = attack.isSudden && bits >= (static_cast<int>(SIZE_POWER) + 2) * FINE ? FINE : 0;
    bits -= fillBits;
    const NCeltBudget budget = NCeltBudget::Code(coder, frame, limits, usedBoosts, slope, bits, wish);
    this->lastEnd = this->lastEnd == 0 ? budget.end : std::clamp(budget.end, this->lastEnd - 1, this->lastEnd + 1);
    this->levels.CodeFine(coder, frame, budget, levelWish);
    bandFrame.total = end - fillBits;
    NCeltShapes coderShapes(coder, spectrum.sizes);
    static_cast<void>(coderShapes.Code(bandFrame, budget, spectrum.values[0], spectrum.values[1], this->seed));
    this->suddenCount = attack.isSudden ? this->suddenCount + 1 : 0;
    if(fillBits > 0)
    {
        coder.CodeBits(this->suddenCount < 2 ? 1 : 0, 1);
    }
    this->levels.CodeRest(coder, frame, budget, levelWish);
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        for(size_t band = 0; band < BAND_COUNT; band++)
        {
            constexpr float MOST = 0.5F;
            this->errors[channel][band] = std::clamp(levelWish.values[channel][band] - this->levels.values[channel][band], -MOST, MOST);
        }
    }
    this->seed = coder.GetRange();
    this->isFirst = false;
    std::vector<quint8> packet = coder.Finish();
    return packet;
}

NCeltPacker::NSpectrum NCeltPacker::MakeSpectrum(const NSpectra& filtered, bool isTransient) const
{
    constexpr float NOTHING = 1e-27F;
    const size_t blockCount = isTransient ? NChoices::BLOCK_COUNT : 1;
    const size_t size = FRAME_SIZE / blockCount;
    const NCosineTransform& transform = NCeltDecoder::GetTransform(isTransient ? 0 : SIZE_POWER);
    const std::array<float, OVERLAP>& window = NCeltDecoder::GetWindow();
    const size_t margin = (size - OVERLAP) / 2; // zeros on both sides of a block
    NSpectrum result;
    std::vector<float> values(size);
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        std::vector<float>& spectrum = result.values[channel];
        spectrum.resize(FRAME_SIZE);
        for(size_t block = 0; block < blockCount; block++)
        {
            std::vector<float> samples(2 * size);
            std::copy_n(filtered[channel].begin() + static_cast<ptrdiff_t>(block * size), size + OVERLAP, samples.begin() + static_cast<ptrdiff_t>(margin));
            for(size_t index = 0; index < OVERLAP; index++)
            {
                samples[margin + index] *= window[index];
                samples[margin + size + index] *= window[OVERLAP - 1 - index];
            }
            transform.Split(samples, values);
            for(size_t index = 0; index < size; index++)
            {
                spectrum[index * blockCount + block] = values[index] * 2 / static_cast<float>(size);
            }
        }
        for(size_t band = 0; band < BAND_COUNT; band++)
        {
            const size_t first = static_cast<size_t>(NCeltBudget::EDGES[band]) << SIZE_POWER;
            const std::span<float> part = std::span(spectrum).subspan(first, static_cast<size_t>(NCeltBudget::GetWidth(band, SIZE_POWER)));
            const float energy = std::sqrt(std::inner_product(part.begin(), part.end(), part.begin(), NOTHING));
            result.sizes[channel][band] = energy;
            result.levels[channel][band] = std::log2(energy) - NCeltLevels::GetMean(band);
            for(float& value : part)
            {
                value /= energy;
            }
        }
    }
    return result;
}

// Energies that hardly change should not jump between two steps.
NCeltPacker::NValues NCeltPacker::AddLastErrors(const NValues& newLevels) const
{
    constexpr float NEAR = 2;
    constexpr float PART = 0.25F;
    NValues result = newLevels;
    for(size_t channel = 0; channel < this->channels; channel++)
    {
        for(size_t band = 0; band < BAND_COUNT; band++)
        {
            const bool isNear = std::abs(newLevels[channel][band] - this->levels.values[channel][band]) < NEAR;
            result[channel][band] -= isNear ? PART * this->errors[channel][band] : 0;
        }
    }
    return result;
}

// Stores the energies as steps from the last frame or on their own, whichever needs less bits.
void NCeltPacker::CodeLevels(NOpusWriter& coder, const NCeltLevels::NWish& wish)
{
    constexpr unsigned POWER = 3;
    NCeltBudget::NFrame frame;
    frame.sizePower = SIZE_POWER;
    frame.channels = static_cast<int>(this->channels);
    NOpusWriter freshCoder = coder;
    NCeltLevels freshLevels = this->levels;
    freshCoder.CodeFlag(true, POWER);
    const int freshLost = freshLevels.CodeCoarse(freshCoder, frame, true, wish);
    if(!this->isFirst)
    {
        NOpusWriter nextCoder = coder;
        NCeltLevels nextLevels = this->levels;
        nextCoder.CodeFlag(false, POWER);
        const int lost = nextLevels.CodeCoarse(nextCoder, frame, false, wish);
        if(lost < freshLost || (lost == freshLost && nextCoder.GetFinePosition() <= freshCoder.GetFinePosition()))
        {
            coder = nextCoder;
            this->levels = nextLevels;
            return;
        }
    }
    coder = freshCoder;
    this->levels = freshLevels;
}

// How much louder the frame is than the last ones
float NCeltPacker::FindLoudness(const NValues& newLevels, bool isTransient)
{
    constexpr float LOWEST = -10;
    constexpr float MOST = 3;
    constexpr float LEAST = -1.5F;
    constexpr float SPEED = 0.02F;
    const float offset = isTransient ? static_cast<float>(SIZE_POWER) / 2 : 0;
    float curve = LOWEST;
    float sum = 0;
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        curve -= 1;
        for(size_t channel = 0; channel < this->channels; channel++)
        {
            curve = std::max(curve, newLevels[channel][band] - offset);
        }
        sum += curve;
    }
    const float average = sum / static_cast<float>(BAND_COUNT);
    this->averageLoudness = this->isFirst ? average : this->averageLoudness;
    const float change = std::clamp(average - this->averageLoudness, LEAST, MOST);
    this->averageLoudness += SPEED * change;
    return change;
}

// How many parts of bits are good for the shapes of a frame
int NCeltPacker::FindSize(int boostBits, float depth, float strength, float loudness) const
{
    const float channelCount = static_cast<float>(this->channels);
    const size_t end = this->lastEnd == 0 ? BAND_COUNT : this->lastEnd;
    const size_t pairEnd = this->channels == 2 ? std::min(this->intensity, end) : 0;
    const int pairWidth = NCeltBudget::EDGES[pairEnd] << SIZE_POWER;
    const float width = static_cast<float>((NCeltBudget::EDGES[end] << SIZE_POWER) + pairWidth);
    const float base = static_cast<float>((this->bitrate / FRAMES - 40 * static_cast<int>(this->channels) - 20) * FINE);
    float target = base;
    if(this->channels == 2)
    {
        // Channels that are almost the same need less.
        constexpr float MOST = 0.8F;
        constexpr float USUAL = 0.1F;
        const float freedom = static_cast<float>(pairWidth - static_cast<int>(pairEnd));
        target -= std::min(MOST * freedom / width * target, (std::min(this->saving, 1.0F) - USUAL) * freedom * FINE);
    }
    constexpr int USUAL_BOOST = 19 << SIZE_POWER;
    constexpr float USUAL_STRENGTH = 0.044F;
    target += static_cast<float>(boostBits - USUAL_BOOST);
    target += (strength - USUAL_STRENGTH) * target;

    // Quiet sound cannot use many bits.
    const float highest = std::max(channelCount * static_cast<float>(NCeltBudget::EDGES[BAND_COUNT - 2] << SIZE_POWER) * FINE * depth, target / 4);
    target = std::min(target, highest);

    constexpr float SUDDEN = 0.2F;
    if(strength < SUDDEN)
    {
        constexpr float PART = 0.0000031F;
        constexpr int HIGH_RATE = 96000;
        constexpr int MOST = 32000;
        target += loudness * PART * static_cast<float>(std::clamp(HIGH_RATE - this->bareRate, 0, MOST)) * target;
    }
    return static_cast<int>(std::min(target, 2 * base));
}

}
