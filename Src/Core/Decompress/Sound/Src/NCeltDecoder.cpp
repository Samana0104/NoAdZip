#include "NCeltDecoder.h"

#include "NCosineTransform.h"

namespace NoAdZip
{

namespace
{

constexpr int FINE = NOpusCoder::FINE;
constexpr float FULL_SIZE = 32768; // The levels count in steps of 16 bits.

}

const NCosineTransform& NCeltDecoder::GetTransform(unsigned sizePower)
{
    static const std::array<NCosineTransform, 4> TRANSFORMS{ NCosineTransform(NCeltDecoder::SHORT_SIZE), NCosineTransform(NCeltDecoder::SHORT_SIZE * 2), NCosineTransform(NCeltDecoder::SHORT_SIZE * 4), NCosineTransform(NCeltDecoder::SHORT_SIZE * 8) };
    return TRANSFORMS[sizePower];
}

const std::array<float, NCeltDecoder::OVERLAP>& NCeltDecoder::GetWindow()
{
    static const std::array<float, OVERLAP> WINDOW = []
    {
        constexpr double HALF_PI = std::numbers::pi / 2;
        std::array<float, OVERLAP> window{};
        for(size_t index = 0; index < window.size(); index++)
        {
            const double rise = std::sin(HALF_PI * (static_cast<double>(index) + 0.5) / static_cast<double>(OVERLAP));
            window[index] = static_cast<float>(std::sin(HALF_PI * rise * rise));
        }
        return window;
    }();
    return WINDOW;
}

NCeltDecoder::NCeltDecoder()
{
    Reset();
}

void NCeltDecoder::Reset()
{
    for(NChannel& channel : this->channels)
    {
        channel = NChannel();
        channel.before.resize(NEcho::MAX_DISTANCE + 2);
    }
    this->levels = NCeltLevels();
    for(size_t channel = 0; channel < MAX_CHANNELS; channel++)
    {
        this->lastLevels[channel].fill(NCeltLevels::SILENCE);
        this->olderLevels[channel].fill(NCeltLevels::SILENCE);
    }
    this->echoes = {};
    this->seed = 0;
}

NCeltDecoder::NSamples NCeltDecoder::Decode(NOpusCoder& coder, const NFrame& frame)
{
    const size_t size = SHORT_SIZE << frame.sizePower;
    const size_t blockCount = size_t{ 1 } << frame.sizePower;
    const int end = static_cast<int>(coder.GetSize() * 8);
    if(frame.channels == 1)
    {
        std::ranges::transform(this->levels.values[0], this->levels.values[1], this->levels.values[0].begin(), [](float one, float other)
                               {
                                   return std::max(one, other);
                               });
    }

    constexpr unsigned SILENCE_POWER = 15;
    constexpr unsigned BLOCK_POWER = 3;
    const bool isSilent = coder.GetPosition() >= end || (coder.GetPosition() == 1 && coder.CodeFlag(false, SILENCE_POWER));
    if(isSilent)
    {
        coder.Skip();
    }
    NEcho echo;
    constexpr int ECHO_BITS = 16;
    if(frame.start == 0 && coder.GetPosition() + ECHO_BITS <= end && coder.CodeFlag(false, 1))
    {
        constexpr quint32 OCTAVES = 6;
        constexpr float STEP = 0.09375F;
        const quint32 octave = coder.CodeNumber(0, OCTAVES);
        echo.distance = (size_t{ 16 } << octave) + coder.CodeBits(0, 4 + octave) - 1;
        echo.gain = STEP * static_cast<float>(coder.CodeBits(0, 3) + 1);
        if(coder.GetPosition() + 2 <= end)
        {
            static constexpr std::array<quint8, 3> SHAPES{ 2, 1, 0 };
            echo.shape = coder.CodeSymbol(0, SHAPES, 2);
        }
    }
    const bool isTransient = frame.sizePower > 0 && coder.GetPosition() + 3 <= end && coder.CodeFlag(false, BLOCK_POWER);
    const bool isFresh = coder.GetPosition() + 3 <= end && coder.CodeFlag(false, BLOCK_POWER);
    static_cast<void>(this->levels.CodeCoarse(coder, frame, isFresh, {}));

    NCeltBands::NFrame bandFrame;
    static_cast<NCeltBudget::NFrame&>(bandFrame) = frame;
    bandFrame.blockCount = isTransient ? blockCount : 1;
    NCeltBands::CodeResolutions(coder, frame, isTransient, {}, false, bandFrame.resolutions);
    if(coder.GetPosition() + 4 <= end)
    {
        static constexpr std::array<quint8, 4> SPREADS{ 25, 23, 2, 0 };
        bandFrame.spread = static_cast<NCeltBands::NSpread>(coder.CodeSymbol(0, SPREADS, 5));
    }
    const NCeltBudget::NValues limits = NCeltBudget::GetLimits(frame);
    int total = end * FINE;
    const NCeltBudget::NValues boosts = NCeltBudget::CodeBoosts(coder, frame, limits, {}, total);
    constexpr int SLOPE_BITS = 6;
    constexpr int USUAL_SLOPE = 5;
    int slope = USUAL_SLOPE;
    if(coder.GetFinePosition() + SLOPE_BITS * FINE <= total)
    {
        static constexpr std::array<quint8, 11> SLOPES{ 126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0 };
        slope = static_cast<int>(coder.CodeSymbol(0, SLOPES, 7));
    }
    int bits = end * FINE - coder.GetFinePosition() - 1;
    const int fillBits = isTransient && frame.sizePower >= 2 && bits >= (static_cast<int>(frame.sizePower) + 2) * FINE ? FINE : 0;
    bits -= fillBits;
    const NCeltBudget budget = NCeltBudget::Code(coder, frame, limits, boosts, slope, bits, {});
    this->levels.CodeFine(coder, frame, budget, {});

    std::vector<float> shapes(size * static_cast<size_t>(frame.channels));
    bandFrame.total = end * FINE - fillBits;
    const std::span<float> left = std::span(shapes).first(size);
    const std::span<float> right = std::span(shapes).subspan(frame.channels == 2 ? size : shapes.size());
    const NCeltBands::NMasks masks = NCeltBands(coder).Code(bandFrame, budget, left, right, this->seed);
    const bool isFilled = fillBits > 0 && coder.CodeBits(0, 1) != 0;
    this->levels.CodeRest(coder, frame, budget, {});
    if(isFilled)
    {
        for(size_t band = frame.start; band < frame.end; band++)
        {
            for(size_t channel = 0; channel < static_cast<size_t>(frame.channels); channel++)
            {
                const size_t first = channel * size + (static_cast<size_t>(NCeltBudget::EDGES[band]) << frame.sizePower);
                const size_t width = static_cast<size_t>(NCeltBudget::GetWidth(band, frame.sizePower));
                Fill(frame, std::span(shapes).subspan(first, width), band, channel, masks[band][channel], budget.shapes[band]);
            }
        }
    }
    if(isSilent)
    {
        for(size_t channel = 0; channel < static_cast<size_t>(frame.channels); channel++)
        {
            this->levels.values[channel].fill(NCeltLevels::SILENCE);
        }
    }

    NSamples result;
    for(size_t index = 0; index < MAX_CHANNELS; index++)
    {
        const size_t source = std::min(index, static_cast<size_t>(frame.channels) - 1);
        const std::vector<float> spectrum = isSilent ? std::vector<float>(size) : MakeSpectrum(frame, std::span(shapes).subspan(source * size, size), source);
        NChannel& channel = this->channels[index];
        std::vector<float> samples = channel.before;
        AddBlocks(channel, spectrum, bandFrame.blockCount, samples);
        const size_t first = channel.before.size();
        AddEcho(samples, first, SHORT_SIZE, this->echoes[0], this->echoes[1]);
        if(size > SHORT_SIZE)
        {
            AddEcho(samples, first + SHORT_SIZE, size - SHORT_SIZE, this->echoes[1], echo);
        }
        result[index] = Flatten(channel, samples, size);
    }
    this->echoes[0] = frame.sizePower > 0 ? echo : this->echoes[1];
    this->echoes[1] = echo;
    Finish(frame, isTransient);
    this->seed = coder.GetRange();
    return result;
}

NCeltDecoder::NSamples NCeltDecoder::Skip(size_t size)
{
    const std::vector<float> spectrum(SHORT_SIZE); // All that is left from the last packet ends here.
    NSamples result;
    for(size_t index = 0; index < MAX_CHANNELS; index++)
    {
        NChannel& channel = this->channels[index];
        std::vector<float> samples = channel.before;
        AddBlocks(channel, spectrum, 1, samples);
        samples.resize(channel.before.size() + size);
        result[index] = Flatten(channel, samples, size);
    }
    this->echoes = {};
    return result;
}

// Remembers what the next packets need.
void NCeltDecoder::Finish(const NFrame& frame, bool isTransient)
{
    if(frame.channels == 1)
    {
        this->levels.values[1] = this->levels.values[0];
    }
    if(!isTransient)
    {
        this->olderLevels = this->lastLevels;
        this->lastLevels = this->levels.values;
    }
    for(size_t channel = 0; channel < MAX_CHANNELS; channel++)
    {
        for(size_t band = 0; band < NCeltBudget::BAND_COUNT; band++)
        {
            float& last = this->lastLevels[channel][band];
            last = std::min(last, this->levels.values[channel][band]);
            if(band < frame.start || band >= frame.end)
            {
                this->levels.values[channel][band] = 0;
                last = NCeltLevels::SILENCE;
                this->olderLevels[channel][band] = NCeltLevels::SILENCE;
            }
        }
    }
}

// Puts noise into short blocks that have got nothing, so that the sound does not stop.
void NCeltDecoder::Fill(const NFrame& frame, std::span<float> values, size_t band, size_t channel, quint32 mask, int bits)
{
    const size_t blockCount = size_t{ 1 } << frame.sizePower;
    const int depth = (1 + bits) / NCeltBudget::GetWidth(band, 0) >> frame.sizePower; // parts of bits for each value
    const float limit = std::exp2(-static_cast<float>(depth) / FINE) / 2;
    float last = this->lastLevels[channel][band];
    float older = this->olderLevels[channel][band];
    if(frame.channels == 1)
    {
        last = std::max(last, this->lastLevels[1][band]);
        older = std::max(older, this->olderLevels[1][band]);
    }
    const float growth = std::max(0.0F, this->levels.values[channel][band] - std::min(last, older));
    const float size = 2 * std::exp2(-growth) * (frame.sizePower == 3 ? std::numbers::sqrt2_v<float> : 1);
    const float noise = std::min(limit, size) / std::sqrt(static_cast<float>(values.size()));
    bool isChanged = false;
    for(size_t block = 0; block < blockCount; block++)
    {
        if((mask >> block & 1) != 0)
        {
            continue;
        }
        for(size_t index = block; index < values.size(); index += blockCount)
        {
            constexpr quint32 SIGN = 0x8000;
            this->seed = NCeltBands::GetNextSeed(this->seed);
            values[index] = (this->seed & SIGN) != 0 ? noise : -noise;
        }
        isChanged = true;
    }
    if(isChanged)
    {
        NCeltBands::SetSize(values, 1);
    }
}

// Gives the bands their loudness.
std::vector<float> NCeltDecoder::MakeSpectrum(const NFrame& frame, std::span<const float> shapes, size_t channel) const
{
    std::vector<float> spectrum(shapes.size());
    for(size_t band = frame.start; band < frame.end; band++)
    {
        constexpr float HIGHEST = 32;
        const float gain = std::exp2(std::min(HIGHEST, this->levels.values[channel][band] + NCeltLevels::GetMean(band))) / FULL_SIZE;
        const size_t first = static_cast<size_t>(NCeltBudget::EDGES[band]) << frame.sizePower;
        const size_t last = static_cast<size_t>(NCeltBudget::EDGES[band + 1]) << frame.sizePower;
        for(size_t index = first; index < last; index++)
        {
            spectrum[index] = shapes[index] * gain;
        }
    }
    return spectrum;
}

// Appends the samples of some blocks. The values of short blocks take turns.
void NCeltDecoder::AddBlocks(NChannel& channel, std::span<const float> spectrum, size_t blockCount, std::vector<float>& out) const
{
    const size_t size = spectrum.size() / blockCount;
    const NCosineTransform& transform = GetTransform(static_cast<unsigned>(std::countr_zero(size / SHORT_SIZE)));
    const std::array<float, OVERLAP>& window = GetWindow();
    std::vector<float> values(size);
    std::vector<float> block(2 * size);
    for(size_t index = 0; index < blockCount; index++)
    {
        for(size_t place = 0; place < size; place++)
        {
            values[place] = spectrum[place * blockCount + index];
        }
        transform.Join(values, block);
        const size_t first = (size - OVERLAP) / 2;
        const size_t start = out.size();
        out.insert(out.end(), block.begin() + static_cast<ptrdiff_t>(first), block.begin() + static_cast<ptrdiff_t>(first + size));
        for(size_t place = 0; place < OVERLAP; place++)
        {
            out[start + place] = out[start + place] * window[place] + channel.rest[place];
            channel.rest[place] = block[first + size + place] * window[OVERLAP - 1 - place];
        }
    }
}

void NCeltDecoder::AddEcho(std::vector<float>& samples, size_t first, size_t count, const NEcho& old, const NEcho& echo)
{
    static constexpr std::array<std::array<float, 3>, 3> SHAPES{ { { 0.306640625F, 0.2170410156F, 0.1296386719F }, { 0.4638671875F, 0.2680664062F, 0 }, { 0.7998046875F, 0.1000976562F, 0 } } };
    if(old.gain == 0 && echo.gain == 0)
    {
        return;
    }
    const auto get = [&samples](size_t place, const NEcho& used)
    {
        const std::array<float, 3>& shape = SHAPES[used.shape];
        const float* const source = samples.data() + place - std::max(used.distance, NEcho::MIN_DISTANCE);
        return used.gain * (shape[0] * source[0] + shape[1] * (source[1] + source[-1]) + shape[2] * (source[2] + source[-2]));
    };
    const bool isSame = old.gain == echo.gain && old.distance == echo.distance && old.shape == echo.shape;
    const std::array<float, OVERLAP>& window = GetWindow();
    for(size_t index = 0; index < count; index++)
    {
        const size_t place = first + index;
        const float part = index < OVERLAP && !isSame ? window[index] * window[index] : 1;
        samples[place] += part * get(place, echo) + (part < 1 ? (1 - part) * get(place, old) : 0);
    }
}

// Undoes the filter that makes high tones louder before they are packed. samples: with the ones from before
std::vector<float> NCeltDecoder::Flatten(NChannel& channel, std::vector<float>& samples, size_t size) const
{
    constexpr float PART = 0.8500061035F;
    std::vector<float> result;
    result.reserve(size);
    for(const float sample : std::span(samples).last(size))
    {
        const float value = sample + channel.last;
        channel.last = PART * value;
        result.push_back(value);
    }
    channel.before.assign(samples.end() - static_cast<ptrdiff_t>(channel.before.size()), samples.end());
    return result;
}

}
