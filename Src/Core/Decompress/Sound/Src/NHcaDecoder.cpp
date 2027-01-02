#include "NHcaDecoder.h"

#include <QFile>

#include "NArchiveError.h"
#include "NCosineTransform.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

using NRole = NHcaHead::NRole;

constexpr size_t SIZE_COUNT = 64;
constexpr unsigned SIZE_BITS = 6;
constexpr unsigned PREFIX_STEPS = 7;     // Finer values have a sign and a fixed size.
constexpr double SIZE_STEP = 53.0 / 128; // the power of two between two sizes

// The factor between two sizes whose numbers differ by index - 63
[[nodiscard]] const std::array<float, 2 * SIZE_COUNT>& GetRatios()
{
    static const std::array<float, 2 * SIZE_COUNT> RATIOS = []
    {
        std::array<float, 2 * SIZE_COUNT> ratios{};
        for(size_t index = 1; index + 2 < ratios.size(); index++) // The first one and the last ones are 0.
        {
            ratios[index] = static_cast<float>(std::exp2((static_cast<double>(index) - (SIZE_COUNT - 1)) * SIZE_STEP));
        }
        return ratios;
    }();
    return RATIOS;
}

// The largest value for each number of steps
[[nodiscard]] constexpr quint32 GetMaxValue(size_t steps)
{
    return steps <= PREFIX_STEPS ? static_cast<quint32>(steps) : (1U << (steps - 4)) - 1;
}

// How well ears hear tones of some frequencies, for the first files. They made the values of the others coarser.
[[nodiscard]] std::vector<quint8> MakeCurve(quint32 rate)
{
    constexpr unsigned UNIT_BITS = 13;
    constexpr size_t LAST = 654;
    QFile file(QStringLiteral(":/Res/Data/hca.bin"));
    const QByteArray base = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    std::vector<quint8> curve(NHcaHead::PART_SIZE, std::numeric_limits<quint8>::max());
    for(size_t band = 0; band < curve.size(); band++)
    {
        const size_t index = (band + 1) * size_t{ rate } >> UNIT_BITS;
        if(index >= LAST || index >= static_cast<size_t>(base.size()))
        {
            break;
        }
        curve[band] = static_cast<quint8>(base[static_cast<qsizetype>(index)]);
    }
    return curve;
}

}

NHcaDecoder::NHcaDecoder(const NHcaHead& head, const NCipherTable& cipher)
    : head(head)
    , cipher(cipher)
    , curve(head.hasCurve ? MakeCurve(head.rate) : std::vector<quint8>(SIZE))
    , channels(head.channels)
{
    for(size_t index = 0; index < this->channels.size(); index++)
    {
        this->channels[index].role = head.roles[index];
        this->channels[index].bandCount = head.baseBands + (head.roles[index] == NRole::SECOND ? 0 : head.stereoBands);
    }
}

bool NHcaDecoder::ReadSizes(NBitSpan& bits, NChannel& channel) const
{
    constexpr unsigned ALL_PLAIN = 6;
    const unsigned changeBits = bits.Read(3);
    const size_t groupCount = this->head.version > NHcaHead::VERSION_2 && channel.role != NRole::SECOND ? this->head.groupCount : 0;
    const size_t count = channel.bandCount + groupCount;
    if(count > SIZE)
    {
        return false;
    }
    if(changeBits == 0)
    {
        channel.sizes.fill(0);
        return true;
    }
    quint32 size = bits.Read(SIZE_BITS);
    channel.sizes[0] = static_cast<quint8>(size);
    for(size_t index = 1; index < count; index++)
    {
        const quint32 full = (1U << changeBits) - 1;
        const quint32 change = changeBits >= ALL_PLAIN ? full : bits.Read(changeBits);
        size = change == full ? bits.Read(SIZE_BITS) : size + change - (full >> 1);
        if(size >= SIZE_COUNT)
        {
            return false;
        }
        channel.sizes[index] = static_cast<quint8>(size);
    }
    for(size_t index = groupCount; index > 0; index--)
    {
        channel.sizes[SIZE - 1 - groupCount + index] = channel.sizes[channel.bandCount - 1 + index];
    }
    return true;
}

bool NHcaDecoder::ReadBalance(NBitSpan& bits, NChannel& channel) const
{
    constexpr unsigned BALANCE_BITS = 4;
    constexpr quint32 UNKNOWN = 15;
    constexpr quint8 MIDDLE = 7;
    constexpr quint32 ALL_PLAIN = 3;
    const bool isOld = this->head.version <= NHcaHead::VERSION_2;
    if(channel.role != NRole::SECOND)
    {
        for(size_t group = 0; group < this->head.groupCount && isOld; group++)
        {
            channel.sizes[SIZE - this->head.groupCount + group] = static_cast<quint8>(bits.Read(SIZE_BITS));
        }
        return true;
    }
    quint32 value = bits.Peek(BALANCE_BITS);
    if(value == UNKNOWN)
    {
        if(isOld)
        {
            channel.balance[0] = UNKNOWN;
        }
        else
        {
            bits.Skip(BALANCE_BITS);
            channel.balance.fill(MIDDLE);
        }
        return true;
    }
    bits.Skip(BALANCE_BITS);
    const quint32 changeKind = isOld ? ALL_PLAIN : bits.Read(2);
    channel.balance[0] = static_cast<quint8>(value);
    for(size_t part = 1; part < channel.balance.size(); part++)
    {
        const quint32 full = (2U << changeKind) - 1;
        const quint32 change = changeKind == ALL_PLAIN ? full : bits.Read(changeKind + 1);
        value = change == full ? bits.Read(BALANCE_BITS) : value + change - (full >> 1);
        if(value > UNKNOWN)
        {
            return false;
        }
        channel.balance[part] = static_cast<quint8>(value);
    }
    return true;
}

// Finds how fine the values of each band are. level: how much noise the packer has allowed
void NHcaDecoder::SetSteps(NChannel& channel, quint32 level) const
{
    constexpr int FINEST = 15;
    // For each distance between the noise and the size of a band
    constexpr std::array<quint8, 66> STEPS{ 14, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10, 10, 10, 10, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 7, 6, 6, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    static const std::array<float, SIZE_COUNT> SCALES = []
    {
        std::array<float, SIZE_COUNT> scales{};
        for(size_t index = 0; index < scales.size(); index++)
        {
            scales[index] = static_cast<float>(std::sqrt(static_cast<double>(SIZE)) * std::exp2((static_cast<double>(index) - (SIZE_COUNT - 1)) * SIZE_STEP));
        }
        return scales;
    }();
    channel.empty.clear();
    channel.filled.clear();
    channel.steps.fill(0);
    for(size_t band = 0; band < channel.bandCount; band++)
    {
        const int size = channel.sizes[band];
        if(size > 0)
        {
            const int noise = this->curve[band] + static_cast<int>((level + static_cast<quint32>(band)) >> 8);
            const int distance = noise + 1 - (5 * size >> 1);
            const int steps = distance < 0 ? FINEST : static_cast<size_t>(distance) < STEPS.size() ? STEPS[static_cast<size_t>(distance)]
                                                                                                   : 0;
            channel.steps[band] = static_cast<quint8>(std::clamp(steps, static_cast<int>(this->head.minSteps), static_cast<int>(this->head.maxSteps)));
            (channel.steps[band] == 0 ? channel.empty : channel.filled).push_back(static_cast<quint8>(band));
        }
        const quint32 maxValue = GetMaxValue(channel.steps[band]);
        channel.factors[band] = SCALES[static_cast<size_t>(size)] * (maxValue == 0 ? 1.0F : 2.0F / static_cast<float>(2 * maxValue + 1));
    }
}

void NHcaDecoder::ReadValues(NBitSpan& bits, const NChannel& channel, NSpectrum& spectrum)
{
    spectrum.fill(0);
    for(size_t band = 0; band < channel.bandCount; band++)
    {
        const unsigned steps = channel.steps[band];
        if(steps == 0)
        {
            continue;
        }
        // The values are sorted as 0, 1, -1, 2, -2, ... With few steps, the first ones have a bit less.
        quint32 index = 0;
        if(steps > PREFIX_STEPS)
        {
            const unsigned count = steps - 3;
            const quint32 code = bits.Read(count);
            if(code < 2)
            {
                bits.SetPos(bits.GetPos() - 1); // Zero has no sign.
                continue;
            }
            index = (code & ~1U) - 1 + (code & 1);
        }
        else
        {
            const quint32 valueCount = 2 * steps + 1;
            const unsigned count = static_cast<unsigned>(std::bit_width(valueCount));
            const quint32 shortCount = (1U << count) - valueCount;
            index = bits.Read(count - 1);
            if(index >= shortCount)
            {
                index = (index << 1 | bits.Read(1)) - shortCount;
            }
        }
        const float value = static_cast<float>((index + 1) / 2);
        spectrum[band] = channel.factors[band] * (index % 2 == 0 ? -value : value);
    }
}

// Newer files fill bands without values with others.
void NHcaDecoder::AddNoise(const NChannel& channel, NSpectrum& spectrum)
{
    constexpr quint32 FACTOR = 0x343FD;
    constexpr quint32 STEP = 0x269EC3;
    constexpr unsigned RANDOM_BITS = 15;
    if(this->head.minSteps > 0 || channel.filled.empty() || (this->head.isMixed && channel.role != NRole::FIRST))
    {
        return;
    }
    for(const quint8 target : channel.empty)
    {
        this->random = this->random * FACTOR + STEP;
        const size_t number = (this->random >> 16 & 0x7FFF) * channel.filled.size() >> RANDOM_BITS;
        const quint8 source = channel.filled[channel.filled.size() - 1 - number];
        const int ratio = std::max(channel.sizes[target] - channel.sizes[source] + static_cast<int>(SIZE_COUNT) - 2, 0);
        spectrum[target] = GetRatios()[static_cast<size_t>(ratio)] * spectrum[source];
    }
}

// The highest bands are copies of the ones below, with a size for each group.
void NHcaDecoder::AddHighBands(const NChannel& channel, NSpectrum& spectrum) const
{
    if(this->head.groupSize == 0 || channel.role == NRole::SECOND)
    {
        return;
    }
    const size_t groupCount = this->head.groupCount;
    const size_t downCount = this->head.version <= NHcaHead::VERSION_2 ? groupCount : groupCount / 2; // Then it goes up again.
    size_t high = this->head.baseBands + this->head.stereoBands;
    ptrdiff_t low = static_cast<ptrdiff_t>(high) - 1;
    for(size_t group = 0; group < groupCount; group++)
    {
        const int size = channel.sizes[SIZE - groupCount + group];
        for(size_t index = 0; index < this->head.groupSize && high < this->head.totalBands && low >= 0; index++)
        {
            const int ratio = std::max(size - channel.sizes[static_cast<size_t>(low)] + static_cast<int>(SIZE_COUNT) - 1, 0);
            spectrum[high] = GetRatios()[static_cast<size_t>(ratio)] * spectrum[static_cast<size_t>(low)];
            high++;
            low += group < downCount ? -1 : 1;
        }
    }
    spectrum[high - 1] = 0;
}

void NHcaDecoder::Mix(size_t part, std::vector<NSpectrum>& spectra) const
{
    constexpr float HIGHEST = 14;
    constexpr float MIDDLE = 7;
    for(size_t index = 0; index + 1 < this->channels.size(); index++)
    {
        if(this->channels[index].role != NRole::FIRST)
        {
            continue;
        }
        NSpectrum& first = spectra[index];
        NSpectrum& second = spectra[index + 1];
        const float left = std::max(HIGHEST - static_cast<float>(this->channels[index + 1].balance[part]), 0.0F) / MIDDLE;
        for(size_t band = this->head.baseBands; band < this->head.totalBands; band++)
        {
            second[band] = first[band] * (2 - left);
            first[band] *= left;
        }
        for(size_t band = 0; band < this->head.baseBands && this->head.isMixed; band++)
        {
            const float sum = first[band] + second[band];
            const float difference = first[band] - second[band];
            first[band] = sum * std::numbers::sqrt2_v<float> / 2;
            second[band] = difference * std::numbers::sqrt2_v<float> / 2;
        }
    }
}

// Turns a spectrum into samples, which overlap with the ones of the last block.
void NHcaDecoder::Join(const NSpectrum& spectrum, NChannel& channel, NSpectrum& samples)
{
    constexpr size_t HALF = SIZE / 2;
    static const NCosineTransform TRANSFORM(SIZE);
    static const NSpectrum WINDOW = []
    {
        const double scale = std::sqrt(2.0 / SIZE);
        NSpectrum window{};
        for(size_t index = 0; index < SIZE; index++)
        {
            const double power = std::pow(static_cast<double>(index + 1) / static_cast<double>(SIZE - index), 3);
            window[index] = static_cast<float>(scale * std::sqrt(power / (1 + power)));
        }
        return window;
    }();
    NSpectrum values{};
    TRANSFORM.Run(spectrum, values);
    for(size_t index = 0; index < HALF; index++)
    {
        samples[index] = WINDOW[index] * values[index + HALF] + channel.rest[index];
        samples[index + HALF] = channel.rest[index + HALF] - WINDOW[index + HALF] * values[SIZE - 1 - index];
        channel.rest[index] = -WINDOW[SIZE - 1 - index] * values[HALF - 1 - index];
        channel.rest[index + HALF] = -WINDOW[HALF - 1 - index] * values[index];
    }
}

bool NHcaDecoder::ReadStart(NBitSpan& bits)
{
    constexpr quint32 START = 0xFFFF;
    if(bits.Read(16) != START)
    {
        return false;
    }
    const quint32 level = bits.Read(9);
    const quint32 noise = (level << 8) - bits.Read(7);
    return std::ranges::all_of(this->channels, [this, &bits, noise](NChannel& channel)
                               {
                                   const bool isRight = ReadSizes(bits, channel) && ReadBalance(bits, channel);
                                   if(isRight)
                                   {
                                       SetSteps(channel, noise);
                                   }
                                   return isRight;
                               });
}

bool NHcaDecoder::IsRight(const NHcaHead& head, const NCipherTable& cipher, std::span<const quint8> packet)
{
    constexpr size_t CHECKSUM_BITS = 16;
    constexpr size_t TOLERANCE = 2; // Some packers use the first bits of the checksum.
    std::vector<quint8> plain(packet.size());
    std::ranges::transform(packet, plain.begin(), [&cipher](quint8 byte)
                           {
                               return cipher[byte];
                           });
    NHcaDecoder decoder(head, cipher);
    NBitSpan bits(plain);
    if(!decoder.ReadStart(bits))
    {
        return false;
    }
    NSpectrum spectrum{};
    for(size_t part = 0; part < NHcaHead::PART_COUNT; part++)
    {
        for(const NChannel& channel : decoder.channels)
        {
            ReadValues(bits, channel, spectrum);
        }
    }
    if(bits.GetPos() + CHECKSUM_BITS > bits.GetSize() + TOLERANCE)
    {
        return false;
    }
    while(bits.GetPos() + CHECKSUM_BITS < bits.GetSize())
    {
        if(bits.ReadFlag())
        {
            return false; // Behind the values there are only zeros.
        }
    }
    return true;
}

void NHcaDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr float LOWEST = -32768;
    constexpr float HIGHEST = 32767;
    std::vector<quint8> plain(packet.size());
    std::ranges::transform(packet, plain.begin(), [this](quint8 byte)
                           {
                               return this->cipher[byte];
                           });
    NBitSpan bits(plain);
    const bool isDamaged = !IS_FUZZING && NHcaHead::GetChecksum(packet) != 0;
    if(isDamaged || !ReadStart(bits))
    {
        ThrowDamaged();
    }
    const size_t count = this->channels.size();
    std::vector<NSpectrum> spectra(count);
    NSpectrum samples{};
    for(size_t part = 0; part < NHcaHead::PART_COUNT; part++)
    {
        for(size_t index = 0; index < count; index++)
        {
            ReadValues(bits, this->channels[index], spectra[index]);
        }
        for(size_t index = 0; index < count; index++)
        {
            AddNoise(this->channels[index], spectra[index]);
            AddHighBands(this->channels[index], spectra[index]);
        }
        Mix(part, spectra);
        const size_t start = out.size();
        out.resize(start + SIZE * count);
        for(size_t index = 0; index < count; index++)
        {
            Join(spectra[index], this->channels[index], samples);
            for(size_t sample = 0; sample < SIZE; sample++)
            {
                out[start + sample * count + index] = static_cast<qint32>(std::lround(std::clamp(samples[sample] * -LOWEST, LOWEST, HIGHEST)));
            }
        }
    }
}

}
