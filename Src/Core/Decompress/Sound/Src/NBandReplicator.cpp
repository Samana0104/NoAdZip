#include "NBandReplicator.h"

#include "NArchiveError.h"
#include "NBandFilter.h"
#include "NBandSound.h"
#include "NBandTables.h"
#include "NStereoParts.h"

namespace NoAdZip
{

namespace
{

using NComplex = NBandFilter::NComplex;

constexpr size_t STEP_COUNT = NBandFilter::STEP_COUNT;
constexpr size_t LOW_COUNT = NBandFilter::LOW_COUNT;
constexpr size_t BAND_COUNT = NBandFilter::BAND_COUNT;
constexpr size_t EARLY_COUNT = 8; // steps of the low tones that are kept from the packet before
constexpr size_t LATE_COUNT = 2;  // steps that the high tones are behind
constexpr size_t TIME_STEPS = 2;  // steps between two borders
constexpr size_t MAX_STEPS = (NBandSound::TIME_COUNT + NBandSound::MAX_LATE) * TIME_STEPS;
constexpr size_t SMOOTH_COUNT = 4; // steps before the current one
constexpr float TINY = 1e-12F;

using NLowSteps = std::array<std::array<NComplex, LOW_COUNT>, EARLY_COUNT + STEP_COUNT>;
using NHighSteps = std::array<std::array<NComplex, NBandLayout::MAX_COUNT>, MAX_STEPS>; // the first band is the lowest high one
using NGains = std::array<float, NBandLayout::MAX_COUNT>;

// Predicts a band from its two steps before. Without that, tones would be copied to the wrong places.
struct NPrediction
{
    NComplex first;
    NComplex second;

    NPrediction(const NLowSteps& low, size_t band)
    {
        constexpr size_t COUNT = STEP_COUNT + 6;
        constexpr float EASE = 1 + 1e-6F;
        constexpr float MAX_POWER = 16;
        NComplex near; // sums of products of steps that are one or two apart
        NComplex nearBefore;
        NComplex far;
        float power = 0;
        float powerBefore = 0;
        for(size_t step = 0; step < COUNT; step++)
        {
            const NComplex now = low[step + 2][band];
            const NComplex last = low[step + 1][band];
            const NComplex older = low[step][band];
            near += now * std::conj(last);
            far += now * std::conj(older);
            nearBefore += last * std::conj(older);
            power += std::norm(last);
            powerBefore += std::norm(older);
        }
        const float determinant = powerBefore * power - std::norm(nearBefore) / EASE;
        this->second = determinant == 0 ? NComplex() : (near * nearBefore - far * power) / determinant;
        this->first = power == 0 ? NComplex() : -(near + this->second * std::conj(nearBefore)) / power;
        if(!(std::norm(this->first) < MAX_POWER && std::norm(this->second) < MAX_POWER))
        {
            this->first = {};
            this->second = {};
        }
    }
};

// A channel, and what it keeps from one packet to the next
class NChannel final
{
public:
    explicit NChannel(bool isDoubled)
        : joiners{ NBandFilter::NJoiner(isDoubled ? BAND_COUNT : LOW_COUNT), NBandFilter::NJoiner(isDoubled ? BAND_COUNT : LOW_COUNT) }
    {
    }

    // isNew: the layout has changed
    void MakeHigh(std::span<const float> in, const NBandLayout* layout, const NBandLayout::NHead& head, bool isNew)
    {
        Split(in);
        // The last packet can have reached into this one.
        std::copy(this->high.begin() + STEP_COUNT, this->high.end(), this->high.begin());
        for(size_t step = MAX_STEPS - STEP_COUNT; step < MAX_STEPS; step++)
        {
            this->high[step].fill({});
        }
        this->lastStart = this->start;
        this->lastEnd = this->end - std::min(this->end, STEP_COUNT);
        this->start = layout != nullptr ? layout->start : LOW_COUNT;
        this->end = STEP_COUNT;
        if(layout != nullptr)
        {
            const NBandSound::NGrid& grid = this->sound.grid;
            this->end = grid.borders[grid.count] * TIME_STEPS;
            for(size_t step = grid.borders[0] * TIME_STEPS; step < this->lastEnd; step++)
            {
                this->high[step].fill({});
            }
            CopyLow(*layout);
            Adjust(*layout, head, isNew);
        }
        else
        {
            this->hadTone.fill(false);
            this->wasHit = false;
        }
    }

    // Joins all bands. With stereo parts, out has two channels.
    void Join(NStereoParts* stereo, std::array<std::vector<float>, 2>& out, size_t channel)
    {
        NStereoParts::NInput bands{};
        for(size_t step = 0; step < NStereoParts::INPUT_COUNT; step++)
        {
            const size_t border = step < this->lastEnd ? this->lastStart : this->start;
            const std::array<NComplex, LOW_COUNT>& low = this->low[step + LATE_COUNT];
            std::copy(low.begin(), low.begin() + static_cast<qptrdiff>(border), bands[step].begin());
            if(step < STEP_COUNT)
            {
                const size_t count = std::min(NBandLayout::MAX_COUNT, BAND_COUNT - border);
                std::copy_n(this->high[step].begin(), count, bands[step].begin() + static_cast<qptrdiff>(border));
            }
        }
        if(stereo != nullptr)
        {
            NBandFilter::NBands left;
            NBandFilter::NBands right;
            stereo->Process(bands, left, right);
            this->joiners[0].Run(left, out[0]);
            this->joiners[1].Run(right, out[1]);
        }
        else
        {
            NBandFilter::NBands both;
            std::copy_n(bands.begin(), both.size(), both.begin());
            this->joiners[0].Run(both, out[channel]);
        }
    }

    NBandSound sound;

private:
    void Split(std::span<const float> in)
    {
        std::copy(this->low.end() - EARLY_COUNT, this->low.end(), this->low.begin());
        for(size_t step = 0; step < EARLY_COUNT; step++)
        {
            std::fill(this->low[step].begin() + static_cast<qptrdiff>(this->start), this->low[step].end(), NComplex());
        }
        NBandFilter::NLowBands bands;
        this->splitter.Run(in, bands);
        std::ranges::copy(bands, this->low.begin() + EARLY_COUNT);
    }

    // Copies the low tones up, and makes them more or less like noise.
    void CopyLow(const NBandLayout& layout)
    {
        // How much of the prediction is taken away, by the flatness of the packet before and of this one
        static constexpr std::array<std::array<float, 4>, 4> STRENGTHS{ { { 0, 0.6F, 0.9F, 0.98F }, { 0.6F, 0.75F, 0.9F, 0.98F }, { 0, 0.75F, 0.9F, 0.98F }, { 0, 0.75F, 0.9F, 0.98F } } };
        constexpr float FALLING = 0.75F;
        constexpr float RISING = 0.90625F;
        constexpr float MIN_STRENGTH = 0.015625F;
        constexpr float MAX_STRENGTH = 0.99609375F;
        for(size_t part = 0; part + 1 < layout.noise.size(); part++)
        {
            const float wanted = STRENGTHS[this->lastFlatness[part]][this->sound.flatness[part]];
            float& strength = this->strengths[part];
            const float weight = wanted < strength ? FALLING : RISING;
            strength = weight * wanted + (1 - weight) * strength;
            strength = strength < MIN_STRENGTH ? 0 : std::min(strength, MAX_STRENGTH);
        }
        this->lastFlatness = this->sound.flatness;

        const NBandSound::NGrid& grid = this->sound.grid;
        size_t band = 0;
        size_t part = 0;
        for(const NBandLayout::NPatch& patch : layout.patches)
        {
            for(size_t source = patch.start; source < patch.start + patch.count; source++, band++)
            {
                while(layout.noise[part + 1] <= layout.start + band)
                {
                    part++;
                }
                const float strength = this->strengths[part];
                const NPrediction prediction(this->low, source);
                const NComplex first = prediction.first * strength;
                const NComplex second = prediction.second * (strength * strength);
                for(size_t step = grid.borders[0] * TIME_STEPS; step < this->end; step++)
                {
                    this->high[step][band] = this->low[step + 2][source] + first * this->low[step + 1][source] + second * this->low[step][source];
                }
            }
        }
    }

    // The sound of one span
    struct NSpan
    {
        NGains wanted{};  // loudness
        NGains current{}; // of the copied tones
        NGains noise{};
        std::array<bool, NBandLayout::MAX_COUNT> isToneHere{}; // a pure tone is added to this band
        std::array<bool, NBandLayout::MAX_COUNT> hasTone{};    // or to one in the same part
        // What is done to the sound
        NGains gains{};
        NGains noiseGains{};
        NGains toneGains{};
    };

    // Gives the copied tones the right loudness, and adds noise and pure tones.
    void Adjust(const NBandLayout& layout, const NBandLayout::NHead& head, bool isNew)
    {
        const NBandSound::NGrid& grid = this->sound.grid;
        const size_t smoothing = head.isSmooth ? SMOOTH_COUNT : 0;
        const size_t begin = grid.borders[0] * TIME_STEPS;
        std::array<bool, NBandLayout::MAX_COUNT> isToneHere{};
        for(size_t part = 0; part + 1 < layout.fine.size(); part++)
        {
            isToneHere[(layout.fine[part] + layout.fine[part + 1]) / 2 - layout.start] = this->sound.hasTone[part];
        }
        if(isNew)
        {
            this->noisePlace = 0;
        }
        std::ranges::copy(this->lastGains, this->gains.begin() + static_cast<qptrdiff>(begin));
        std::ranges::copy(this->lastNoiseGains, this->noiseGains.begin() + static_cast<qptrdiff>(begin));
        size_t noiseSpan = 0;
        for(size_t index = 0; index < grid.count; index++)
        {
            const size_t from = grid.borders[index] * TIME_STEPS;
            const size_t to = grid.borders[index + 1] * TIME_STEPS;
            while(noiseSpan + 1 < grid.noiseCount && grid.noiseBorders[noiseSpan + 1] <= grid.borders[index])
            {
                noiseSpan++;
            }
            const bool isHit = grid.hit == index || (index == 0 && this->wasHit);
            NSpan span;
            for(size_t band = 0; band < layout.count; band++)
            {
                // A tone starts with the loud sound, unless it was there before.
                span.isToneHere[band] = isToneHere[band] && (!grid.hit || index >= *grid.hit || this->hadTone[band]);
            }
            Measure(layout, head, index, noiseSpan, span);
            Limit(layout, head, isHit, span);
            if(index == 0 && isNew)
            {
                for(size_t step = 0; step < SMOOTH_COUNT; step++)
                {
                    this->gains[begin + step] = span.gains;
                    this->noiseGains[begin + step] = span.noiseGains;
                }
            }
            for(size_t step = from; step < to; step++)
            {
                this->gains[step + SMOOTH_COUNT] = span.gains;
                this->noiseGains[step + SMOOTH_COUNT] = span.noiseGains;
            }
            for(size_t step = from; step < to; step++)
            {
                Apply(layout, step, isHit ? 0 : smoothing, isHit, span);
            }
            if(index + 1 == grid.count)
            {
                this->hadTone = span.isToneHere;
            }
        }
        this->wasHit = grid.hit == grid.count;
        // The next packet starts where this one ends.
        for(size_t step = 0; step < SMOOTH_COUNT; step++)
        {
            this->lastGains[step] = this->gains[this->end + step];
            this->lastNoiseGains[step] = this->noiseGains[this->end + step];
        }
    }

    void Measure(const NBandLayout& layout, const NBandLayout::NHead& head, size_t index, size_t noiseSpan, NSpan& span) const
    {
        const NBandSound::NGrid& grid = this->sound.grid;
        const size_t from = grid.borders[index] * TIME_STEPS;
        const size_t to = grid.borders[index + 1] * TIME_STEPS;
        const std::vector<size_t>& parts = layout.GetParts(grid.isFine[index]);
        NGains sums{};
        for(size_t step = from; step < to; step++)
        {
            for(size_t band = 0; band < layout.count; band++)
            {
                sums[band] += std::norm(this->high[step][band]);
            }
        }
        for(size_t part = 0; part + 1 < parts.size(); part++)
        {
            const size_t first = parts[part] - layout.start;
            const size_t last = parts[part + 1] - layout.start;
            const float whole = std::accumulate(sums.begin() + static_cast<qptrdiff>(first), sums.begin() + static_cast<qptrdiff>(last), 0.0F) / static_cast<float>(last - first);
            const bool hasTone = std::any_of(span.isToneHere.begin() + static_cast<qptrdiff>(first), span.isToneHere.begin() + static_cast<qptrdiff>(last), std::identity());
            for(size_t band = first; band < last; band++)
            {
                span.wanted[band] = this->sound.levels[index][part];
                span.current[band] = (head.isBandWise ? whole : sums[band]) / static_cast<float>(to - from);
                span.hasTone[band] = hasTone;
            }
        }
        for(size_t part = 0; part + 1 < layout.noise.size(); part++)
        {
            for(size_t band = layout.noise[part] - layout.start; band < layout.noise[part + 1] - layout.start; band++)
            {
                span.noise[band] = this->sound.noise[noiseSpan][part];
            }
        }
    }

    static void Limit(const NBandLayout& layout, const NBandLayout::NHead& head, bool isHit, NSpan& span)
    {
        constexpr std::array<float, 4> LIMITS{ 0.70795F, 1, 1.41254F, 1e10F };
        constexpr float MAX_GAIN = 1e5F;
        constexpr float MAX_BOOST = 1.584893192F;
        for(size_t part = 0; part + 1 < layout.limits.size(); part++)
        {
            float wanted = TINY;
            float current = TINY;
            for(size_t band = layout.limits[part]; band < layout.limits[part + 1]; band++)
            {
                wanted += span.wanted[band];
                current += span.current[band];
            }
            const float highest = std::min(std::sqrt(wanted / current) * LIMITS[head.limit], MAX_GAIN);
            float result = TINY;
            for(size_t band = layout.limits[part]; band < layout.limits[part + 1]; band++)
            {
                const float noise = span.noise[band];
                const float level = span.wanted[band] / (1 + noise);
                float gain = span.hasTone[band] ? level * noise : isHit ? span.wanted[band]
                                                                        : level;
                gain = std::sqrt(gain / (1 + span.current[band]));
                float noiseGain = std::sqrt(level * noise);
                if(gain > highest)
                {
                    noiseGain *= highest / gain;
                    gain = highest;
                }
                const float tone = span.isToneHere[band] ? std::sqrt(level) : 0;
                result += span.current[band] * gain * gain + tone * tone + (tone == 0 && !isHit ? noiseGain * noiseGain : 0);
                span.gains[band] = gain;
                span.noiseGains[band] = noiseGain;
                span.toneGains[band] = tone;
            }
            const float boost = std::min(std::sqrt(wanted / result), MAX_BOOST);
            for(size_t band = layout.limits[part]; band < layout.limits[part + 1]; band++)
            {
                span.gains[band] *= boost;
                span.noiseGains[band] *= boost;
                span.toneGains[band] *= boost;
            }
        }
    }

    void Apply(const NBandLayout& layout, size_t step, size_t smoothing, bool isHit, const NSpan& span)
    {
        static constexpr std::array<float, SMOOTH_COUNT + 1> WEIGHTS{ 0.03183050093751F, 0.11516383427084F, 0.21816949906249F, 0.30150283239582F, 0.33333333333333F };
        constexpr std::array<NComplex, 4> TURNS{ NComplex(1, 0), NComplex(0, 1), NComplex(-1, 0), NComplex(0, -1) };
        const std::span<const NComplex> noise = NBandTables::GetNoise();
        const NComplex turned = TURNS[this->turn];
        this->turn = (this->turn + 1) % TURNS.size();
        for(size_t band = 0; band < layout.count; band++)
        {
            float gain = this->gains[step + SMOOTH_COUNT][band];
            float noiseGain = this->noiseGains[step + SMOOTH_COUNT][band];
            if(smoothing > 0)
            {
                gain = 0;
                noiseGain = 0;
                for(size_t index = 0; index < WEIGHTS.size(); index++)
                {
                    gain += this->gains[step + index][band] * WEIGHTS[index];
                    noiseGain += this->noiseGains[step + index][band] * WEIGHTS[index];
                }
            }
            this->noisePlace = (this->noisePlace + 1) % NBandTables::NOISE_SIZE;
            NComplex& value = this->high[step][band];
            value *= gain;
            if(span.toneGains[band] != 0)
            {
                value += span.toneGains[band] * ((layout.start + band) % 2 == 0 ? turned : std::conj(turned));
            }
            else if(!isHit)
            {
                value += noise[this->noisePlace] * noiseGain;
            }
        }
    }

    NBandFilter::NSplitter splitter;
    std::array<NBandFilter::NJoiner, 2> joiners;
    NLowSteps low{};
    NHighSteps high{};
    size_t start = LOW_COUNT; // the first high band
    size_t end = STEP_COUNT;
    size_t lastStart = LOW_COUNT;
    size_t lastEnd = 0; // where the high tones of the last packet end in this one
    std::array<NBandSound::NFlatness, NBandLayout::MAX_NOISE_PARTS> lastFlatness{};
    std::array<float, NBandLayout::MAX_NOISE_PARTS> strengths{};
    std::array<bool, NBandLayout::MAX_COUNT> hadTone{};
    bool wasHit = false; // a loud sound started at the end of the last packet
    std::array<NGains, MAX_STEPS + SMOOTH_COUNT> gains{};
    std::array<NGains, MAX_STEPS + SMOOTH_COUNT> noiseGains{};
    std::array<NGains, SMOOTH_COUNT> lastGains{};
    std::array<NGains, SMOOTH_COUNT> lastNoiseGains{};
    size_t noisePlace = 0;
    size_t turn = 0;
};

}

class NBandReplicator::NState final
{
public:
    NState(quint32 rate, size_t channelCount, bool isDoubled)
        : rate(rate * 2)
        , channelCount(channelCount)
    {
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            this->channels.push_back(std::make_unique<NChannel>(isDoubled));
        }
    }

    void Read(NBitSpan& bits, size_t end, bool hasChecksum)
    {
        constexpr size_t CHECKSUM_BITS = 10;
        this->hasData = false;
        bits.Skip(hasChecksum ? CHECKSUM_BITS : 0);
        try
        {
            if(bits.ReadFlag())
            {
                const NBandLayout::NHead::NEdges edges = this->head.edges;
                this->head.Read(bits);
                if(!this->hasHead || !(edges == this->head.edges))
                {
                    this->isNew = true;
                }
                this->hasHead = false;
                this->layout = NBandLayout(this->head, this->rate);
                this->hasHead = true;
            }
            if(!this->hasHead)
            {
                return;
            }
            for(const std::unique_ptr<NChannel>& channel : this->channels)
            {
                channel->sound.StartPacket();
            }
            if(this->channelCount == 1)
            {
                ReadSingle(bits);
            }
            else
            {
                ReadPair(bits);
            }
            ReadMore(bits, end);
            this->hasData = bits.GetPos() <= end;
        }
        catch(const NArchiveError&)
        {
            // The low tones are still good.
            this->hasHead = false;
            this->hasData = false;
        }
    }

    void Process(std::array<std::vector<float>, 2>& sound, bool makesStereo)
    {
        const NBandLayout* const used = this->hasData ? &this->layout : nullptr;
        for(size_t index = 0; index < this->channelCount; index++)
        {
            NChannel& channel = *this->channels[index];
            channel.MakeHigh(sound[index], used, this->head, this->isNew);
            channel.Join(makesStereo ? &this->stereo : nullptr, sound, index);
        }
        this->isNew = this->isNew && !this->hasData;
        this->hasData = false;
    }

    [[nodiscard]] bool HasStereoParts() const
    {
        return this->hasStereoParts;
    }

private:
    // Spans that are not divided always have fine levels.
    [[nodiscard]] bool IsCoarse(const NBandSound& sound) const
    {
        return this->head.isCoarse && (sound.grid.count > 1 || this->isDivided);
    }

    void ReadGrid(NBitSpan& bits, NBandSound& sound)
    {
        this->isDivided = bits.Peek(2) != 0;
        sound.grid.Read(bits);
    }

    void ReadSingle(NBitSpan& bits)
    {
        constexpr size_t UNUSED_BITS = 4;
        NBandSound& sound = this->channels[0]->sound;
        bits.Skip(bits.ReadFlag() ? UNUSED_BITS : 0);
        ReadGrid(bits, sound);
        const bool isCoarse = IsCoarse(sound);
        sound.ReadDirections(bits);
        sound.ReadFlatness(bits, this->layout);
        sound.ReadLevels(bits, this->layout, isCoarse, false);
        sound.ReadNoise(bits, this->layout, false);
        sound.ReadTones(bits, this->layout);
        sound.SetValues(isCoarse);
    }

    void ReadPair(NBitSpan& bits)
    {
        constexpr size_t UNUSED_BITS = 8;
        NBandSound& left = this->channels[0]->sound;
        NBandSound& right = this->channels[1]->sound;
        bits.Skip(bits.ReadFlag() ? UNUSED_BITS : 0);
        const bool isShared = bits.ReadFlag();
        ReadGrid(bits, left);
        const bool isLeftCoarse = IsCoarse(left);
        if(isShared)
        {
            right.grid = left.grid;
        }
        else
        {
            ReadGrid(bits, right);
        }
        const bool isRightCoarse = IsCoarse(right);
        left.ReadDirections(bits);
        right.ReadDirections(bits);
        left.ReadFlatness(bits, this->layout);
        if(isShared)
        {
            right.flatness = left.flatness;
            left.ReadLevels(bits, this->layout, isLeftCoarse, false);
            left.ReadNoise(bits, this->layout, false);
            right.ReadLevels(bits, this->layout, isLeftCoarse, true);
            right.ReadNoise(bits, this->layout, true);
            NBandSound::SetValues(left, right, isLeftCoarse);
        }
        else
        {
            right.ReadFlatness(bits, this->layout);
            left.ReadLevels(bits, this->layout, isLeftCoarse, false);
            right.ReadLevels(bits, this->layout, isRightCoarse, false);
            left.ReadNoise(bits, this->layout, false);
            right.ReadNoise(bits, this->layout, false);
            left.SetValues(isLeftCoarse);
            right.SetValues(isRightCoarse);
        }
        left.ReadTones(bits, this->layout);
        right.ReadTones(bits, this->layout);
    }

    void ReadMore(NBitSpan& bits, size_t end)
    {
        constexpr quint32 STEREO = 2;
        constexpr quint32 LARGE = 15;
        if(!bits.ReadFlag())
        {
            return;
        }
        size_t size = bits.Read(4);
        size += size == LARGE ? bits.Read(8) : 0;
        const size_t moreEnd = bits.GetPos() + size * 8;
        if(size > 0 && moreEnd <= end && bits.Read(2) == STEREO && this->channelCount == 1)
        {
            this->stereo.Read(bits, moreEnd);
            this->hasStereoParts = true;
        }
        bits.SetPos(moreEnd);
    }

    quint32 rate;
    size_t channelCount;
    NBandLayout::NHead head;
    bool hasHead = false;
    bool isNew = true;
    bool isDivided = false;
    NBandLayout layout;
    std::vector<std::unique_ptr<NChannel>> channels;
    bool hasData = false; // for this packet
    NStereoParts stereo;
    bool hasStereoParts = false;
};

NBandReplicator::NBandReplicator(quint32 rate, size_t channelCount, bool isDoubled)
    : state(std::make_unique<NState>(rate, channelCount, isDoubled))
{
}

NBandReplicator::~NBandReplicator() = default;

void NBandReplicator::Read(NBitSpan& bits, size_t end, bool hasChecksum)
{
    this->state->Read(bits, end, hasChecksum);
}

void NBandReplicator::Process(std::array<std::vector<float>, 2>& sound, bool makesStereo)
{
    this->state->Process(sound, makesStereo);
}

bool NBandReplicator::HasStereoParts() const
{
    return this->state->HasStereoParts();
}

}
