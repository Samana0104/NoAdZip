#include "NVoiceDecoder.h"

#include "NVoiceMath.h"

namespace NoAdZip
{

namespace
{

using NTables = NVoiceTables;

constexpr quint32 SHORT_COUNT = 480; // 10 milliseconds
constexpr quint32 LONG_COUNT = 960;
constexpr unsigned POWER = NTables::POWER;

}

NVoiceDecoder::NSamples NVoiceDecoder::Decode(NOpusCoder& coder, const NFrame& frame)
{
    using NLink = NVoiceChannel::NLink;
    SetFrame(frame);
    const size_t frameCount = std::max<size_t>(frame.count / LONG_COUNT, 1);
    const NHead head = ReadHead(coder, frame.channels, frameCount);
    SkipCopies(coder, head, frameCount);

    NSamples result;
    for(size_t index = 0; index < frameCount; index++)
    {
        const bool isStereo = frame.channels == MAX_CHANNELS;
        const NSideFilter filter = isStereo ? ReadSideFilter(coder) : NSideFilter{};
        const bool hasSide = isStereo && (head.hasVoice[1][index] || coder.CodeSymbol(0, NTables::SIDE_FLAG, POWER) == 0);
        if(isStereo && hasSide && !this->hadSide)
        {
            this->channels[1].Restart();
        }
        std::array<std::vector<qint16>, MAX_CHANNELS> sound;
        for(size_t channel = 0; channel < frame.channels; channel++)
        {
            if(channel == 0 || hasSide)
            {
                const NLink link = index == 0 ? NLink::NONE : channel > 0 && !this->hadSide ? NLink::SOUND
                                                                                            : NLink::ALL;
                const std::span<const qint16> samples = this->channels[channel].Decode(coder, head.hasVoice[channel][index], link);
                sound[channel].assign(samples.begin(), samples.end());
            }
            else
            {
                sound[channel].resize(sound[0].size());
            }
        }
        this->hadSide = !isStereo || hasSide;
        if(isStereo)
        {
            Split(sound[0], sound[1], filter);
        }
        AddSamples(sound, result);
    }
    return result;
}

NVoiceDecoder::NSamples NVoiceDecoder::Skip(quint32 count)
{
    NSamples result;
    while(this->partCount > 0 && result[0].size() < count)
    {
        std::array<std::vector<qint16>, MAX_CHANNELS> sound;
        for(size_t channel = 0; channel < this->frame.channels; channel++)
        {
            const std::span<const qint16> samples = this->channels[channel].Fade();
            sound[channel].assign(samples.begin(), samples.end());
        }
        if(this->frame.channels == MAX_CHANNELS)
        {
            Split(sound[0], sound[1], NSideFilter(this->sideFilter));
        }
        AddSamples(sound, result);
    }
    for(std::vector<float>& samples : result)
    {
        samples.resize(count);
    }
    return result;
}

void NVoiceDecoder::SetFrame(const NFrame& frame)
{
    const size_t before = this->partCount == 0 ? 0 : this->frame.channels;
    if(frame.channels > before)
    {
        this->channels[1] = NVoiceChannel();
    }
    this->isMixing = frame.channels == 1 && before == MAX_CHANNELS && frame.rate == this->frame.rate;
    this->partCount = frame.count == SHORT_COUNT ? 2 : 4;
    for(size_t channel = 0; channel < frame.channels; channel++)
    {
        this->channels[channel].SetSize(frame.rate, this->partCount);
        this->resamplers[channel].SetRate(frame.rate);
    }
    if(frame.channels == MAX_CHANNELS && before < MAX_CHANNELS)
    {
        this->sideFilter = {};
        this->last[1] = {};
        this->resamplers[1] = this->resamplers[0];
    }
    this->frame = frame;
}

NVoiceDecoder::NHead NVoiceDecoder::ReadHead(NOpusCoder& coder, size_t channelCount, size_t frameCount)
{
    NHead head;
    std::array<bool, MAX_CHANNELS> hasCopies{};
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        for(size_t frame = 0; frame < frameCount; frame++)
        {
            head.hasVoice[channel][frame] = coder.CodeFlag(false, 1);
        }
        hasCopies[channel] = coder.CodeFlag(false, 1);
    }
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        if(!hasCopies[channel])
        {
            continue;
        }
        size_t flags = 1;
        if(frameCount > 1)
        {
            const std::span<const quint8> table = frameCount == 2 ? std::span<const quint8>(NTables::TWO_COPIES) : std::span<const quint8>(NTables::THREE_COPIES);
            flags = coder.CodeSymbol(0, table, POWER) + 1;
        }
        for(size_t frame = 0; frame < frameCount; frame++)
        {
            head.hasCopy[channel][frame] = (flags >> frame & 1) != 0;
        }
    }
    return head;
}

void NVoiceDecoder::SkipCopies(NOpusCoder& coder, const NHead& head, size_t frameCount)
{
    for(size_t index = 0; index < frameCount; index++)
    {
        for(size_t channel = 0; channel < this->frame.channels; channel++)
        {
            if(!head.hasCopy[channel][index])
            {
                continue;
            }
            if(channel == 0 && this->frame.channels == MAX_CHANNELS)
            {
                static_cast<void>(ReadSideFilter(coder));
                if(!head.hasCopy[1][index])
                {
                    static_cast<void>(coder.CodeSymbol(0, NTables::SIDE_FLAG, POWER));
                }
            }
            const bool isLinked = index > 0 && head.hasCopy[channel][index - 1];
            this->channels[channel].Skip(coder, isLinked ? NVoiceChannel::NLink::ALL : NVoiceChannel::NLink::NONE);
        }
    }
}

NVoiceDecoder::NSideFilter NVoiceDecoder::ReadSideFilter(NOpusCoder& coder)
{
    constexpr size_t ROUGH = 5;
    constexpr size_t STEPS = 3;
    constexpr qint32 HALF_STEP = 6554; // a tenth
    const size_t both = coder.CodeSymbol(0, NTables::SIDE_FILTERS, POWER);
    const std::array<size_t, 2> rough{ both / ROUGH, both % ROUGH };
    NSideFilter filter{};
    for(size_t index = 0; index < filter.size(); index++)
    {
        const size_t value = rough[index] * STEPS + coder.CodeSymbol(0, NTables::THREE, POWER);
        const qint32 fine = static_cast<qint32>(coder.CodeSymbol(0, NTables::FIVE, POWER));
        const qint32 low = NTables::SIDE_FILTER_VALUES[value];
        filter[index] = low + NVoiceMath::Multiply(NTables::SIDE_FILTER_VALUES[value + 1] - low, HALF_STEP) * (2 * fine + 1);
    }
    filter[0] -= filter[1];
    return filter;
}

// Turns the middle and the side into left and right. The result has a delay of one sample.
void NVoiceDecoder::Split(std::vector<qint16>& middle, std::vector<qint16>& side, const NSideFilter& filter)
{
    constexpr quint32 CHANGES = 125; // The filter changes for 8 milliseconds.
    constexpr qint32 FULL = 1 << 16;
    const size_t size = middle.size();
    middle.insert(middle.begin(), this->last[0].begin(), this->last[0].end());
    side.insert(side.begin(), this->last[1].begin(), this->last[1].end());
    std::copy(middle.end() - 2, middle.end(), this->last[0].begin());
    std::copy(side.end() - 2, side.end(), this->last[1].begin());
    const size_t changeSize = this->frame.rate / CHANGES;
    const qint32 part = FULL / static_cast<qint32>(changeSize);
    NSideFilter used = this->sideFilter;
    NSideFilter steps{};
    for(size_t index = 0; index < steps.size(); index++)
    {
        steps[index] = static_cast<qint32>(NVoiceMath::Round(qint64{ static_cast<qint16>(filter[index] - used[index]) } * part, 16));
    }
    this->sideFilter = filter;
    std::vector<qint16> left(size);
    std::vector<qint16> right(size);
    for(size_t index = 0; index < size; index++)
    {
        for(size_t place = 0; place < used.size(); place++)
        {
            used[place] = index < changeSize ? used[place] + steps[place] : filter[place];
        }
        const qint32 center = middle[index + 1];
        const qint32 low = (middle[index] + middle[index + 2] + 2 * center) * (1 << 9);
        const qint32 sum = side[index + 1] * (1 << 8) + NVoiceMath::Multiply(low, used[0]) + NVoiceMath::Multiply(center * (1 << 11), used[1]);
        const qint32 difference = NVoiceMath::LimitSample(NVoiceMath::Round(sum, 8));
        left[index] = NVoiceMath::LimitSample(center + difference);
        right[index] = NVoiceMath::LimitSample(center - difference);
    }
    middle = std::move(left);
    side = std::move(right);
}

// Gives the samples their rate. A single channel becomes two.
void NVoiceDecoder::AddSamples(std::array<std::vector<qint16>, MAX_CHANNELS>& sound, NSamples& out)
{
    if(this->frame.channels == MAX_CHANNELS)
    {
        this->resamplers[0].Add(sound[0], out[0]);
        this->resamplers[1].Add(sound[1], out[1]);
        return;
    }
    std::vector<qint16>& samples = sound[0];
    samples.insert(samples.begin(), this->last[0].begin(), this->last[0].end());
    std::copy(samples.end() - 2, samples.end(), this->last[0].begin());
    const std::span<const qint16> used = std::span<const qint16>(samples).subspan(1, samples.size() - 2);
    this->resamplers[0].Add(used, out[0]);
    if(this->isMixing)
    {
        // The second channel ends its own sound first.
        this->resamplers[1].Add(used, out[1]);
        this->isMixing = false;
        return;
    }
    const size_t done = out[1].size();
    out[1].insert(out[1].end(), out[0].begin() + static_cast<ptrdiff_t>(done), out[0].end());
}

}
