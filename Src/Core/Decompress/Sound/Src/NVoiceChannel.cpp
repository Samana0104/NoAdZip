#include "NVoiceChannel.h"

#include "NVoiceMath.h"

namespace NoAdZip
{

namespace
{

using NMath = NVoiceMath;
using NTables = NVoiceTables;

constexpr quint32 LOW_RATE = 8000;
constexpr quint32 HIGH_RATE = 16000;
constexpr int FIRST_GAIN = 10;
constexpr unsigned SAMPLE_BITS = 14; // behind the point, for samples with more bits
constexpr int MAX_GAIN = 63;
constexpr size_t NO_BLEND = 4; // The frame has one filter.

// Turns a logarithm with 7 bits behind the point back.
[[nodiscard]] qint32 GetPower(qint32 value)
{
    constexpr qint32 HIGHEST = 3967;
    constexpr qint32 BITS = 7;
    constexpr qint32 ONE = 1 << BITS;
    constexpr qint32 CURVE = -174;
    constexpr qint32 SMALL = 2048;
    if(value >= HIGHEST)
    {
        return std::numeric_limits<qint32>::max();
    }
    const qint32 base = 1 << (value >> BITS);
    const qint32 rest = value & (ONE - 1);
    const qint32 curve = rest + NMath::Multiply(rest * (ONE - rest), CURVE);
    return value < SMALL ? base + (base * curve >> BITS) : base + (base >> BITS) * curve;
}

// A table with a row for each part of a frame
template <size_t COLUMNS, size_t ROWS>
[[nodiscard]] int GetStep(const std::array<std::array<qint8, COLUMNS>, ROWS>& steps, size_t part, size_t curve)
{
    return steps[part][curve];
}

}

void NVoiceChannel::SetSize(quint32 rate, size_t partCount)
{
    constexpr quint32 PARTS = 200; // in a second
    this->partCount = partCount;
    if(this->rate == rate)
    {
        return;
    }
    this->rate = rate;
    this->partSize = rate / PARTS;
    this->historySize = this->partSize * MAX_PARTS;
    this->tables = rate == HIGH_RATE ? &NTables::HIGH_LINES : &NTables::LOW_LINES;
    this->order = this->tables->order;
    this->sound.assign(this->historySize * 2, 0);
    this->source.assign(this->historySize * 2, 0);
    this->usedSize = 0;
    Restart();
}

void NVoiceChannel::Restart()
{
    std::ranges::fill(this->sound, qint16{ 0 });
    this->last.fill(0);
    this->gainIndex = FIRST_GAIN;
    this->isFirst = true;
}

size_t NVoiceChannel::GetFrameSize() const
{
    return this->partCount * this->partSize;
}

void NVoiceChannel::Skip(NOpusCoder& coder, NLink link)
{
    static_cast<void>(Read(coder, true, link));
}

std::span<const qint16> NVoiceChannel::Decode(NOpusCoder& coder, bool hasVoice, NLink link)
{
    Move();
    NFrame frame = Read(coder, hasVoice, link);
    frame.blend = this->isFirst ? NO_BLEND : frame.blend;
    const std::array<qint32, MAX_PARTS> gains = GetGains(frame, link);
    const NVoiceLines::NLines now = NVoiceLines::Read(*this->tables, frame.book, frame.lines);
    std::array<NVoiceLines::NFilter, 2> filters;
    filters[1] = NVoiceLines::MakeFilter(now, this->order);
    filters[0] = filters[1];
    if(frame.blend < NO_BLEND)
    {
        NVoiceLines::NLines blended{};
        for(size_t index = 0; index < this->order; index++)
        {
            const qint32 before = this->lines[index];
            blended[index] = before + (static_cast<qint32>(frame.blend) * (now[index] - before) >> 2);
        }
        filters[0] = NVoiceLines::MakeFilter(blended, this->order);
    }
    this->lines = now;
    this->filter = filters[1];
    Make(frame, gains, filters);
    this->isFirst = false;
    return std::span(this->sound).subspan(this->historySize, GetFrameSize());
}

std::span<const qint16> NVoiceChannel::Fade()
{
    Move();
    // The filter goes on without pulses, and gets weaker from sample to sample.
    constexpr double PART = 0.97;
    NFrame frame;
    std::array<NVoiceLines::NFilter, 2> filters;
    double scale = 1;
    for(size_t index = 0; index < this->order; index++)
    {
        scale *= PART;
        filters[0][index] = static_cast<qint16>(this->filter[index] * scale);
    }
    filters[1] = filters[0];
    std::array<qint32, MAX_PARTS> gains{};
    gains.fill(this->gain);
    frame.offset = std::numeric_limits<size_t>::max();
    Make(frame, gains, filters);
    this->gainIndex = FIRST_GAIN;
    return std::span(this->sound).subspan(this->historySize, GetFrameSize());
}

// Keeps the last samples in front of the next frame.
void NVoiceChannel::Move()
{
    std::copy_n(this->sound.begin() + static_cast<ptrdiff_t>(this->usedSize), this->historySize, this->sound.begin());
    this->usedSize = GetFrameSize();
}

NVoiceChannel::NFrame NVoiceChannel::Read(NOpusCoder& coder, bool hasVoice, NLink link)
{
    constexpr unsigned POWER = NTables::POWER;
    constexpr int FINE_GAINS = 8;
    constexpr int MIDDLE = 4; // of the steps for a line
    NFrame frame;
    const size_t kind = hasVoice ? coder.CodeSymbol(0, NTables::KINDS, POWER) + 2 : coder.CodeSymbol(0, NTables::QUIET_KINDS, POWER);
    frame.kind = static_cast<NKind>(kind / 2);
    frame.offset = kind % 2;
    for(size_t part = 0; part < this->partCount; part++)
    {
        if(part == 0 && link != NLink::ALL)
        {
            frame.gains[0] = static_cast<int>(coder.CodeSymbol(0, NTables::GAINS[kind / 2], POWER)) * FINE_GAINS;
            frame.gains[0] += static_cast<int>(coder.CodeSymbol(0, NTables::EIGHT, POWER));
        }
        else
        {
            frame.gains[part] = static_cast<int>(coder.CodeSymbol(0, NTables::GAIN_STEPS, POWER));
        }
    }

    const size_t bookCount = this->tables->books.size() / 2;
    frame.book = coder.CodeSymbol(0, this->tables->books.subspan(frame.kind == NKind::VOICE ? bookCount : 0, bookCount), POWER);
    for(size_t index = 0; index < this->order; index++)
    {
        int step = static_cast<int>(coder.CodeSymbol(0, NVoiceLines::GetPart(*this->tables, frame.book, index).steps, POWER));
        if(step == 0)
        {
            step -= static_cast<int>(coder.CodeSymbol(0, NTables::FAR_LINES, POWER));
        }
        else if(step == 2 * MIDDLE)
        {
            step += static_cast<int>(coder.CodeSymbol(0, NTables::FAR_LINES, POWER));
        }
        frame.lines[index] = step - MIDDLE;
    }
    frame.blend = this->partCount == MAX_PARTS ? coder.CodeSymbol(0, NTables::BLEND, POWER) : NO_BLEND;
    if(frame.kind == NKind::VOICE)
    {
        ReadVoice(coder, link, frame);
    }
    this->wasVoice = frame.kind == NKind::VOICE;
    frame.seed = static_cast<quint32>(coder.CodeSymbol(0, NTables::FOUR, POWER));
    ReadPulses(coder, frame);
    return frame;
}

void NVoiceChannel::ReadVoice(NOpusCoder& coder, NLink link, NFrame& frame)
{
    constexpr unsigned POWER = NTables::POWER;
    constexpr int STEP_MIDDLE = 9;
    constexpr quint32 THOUSAND = 1000;
    const int step = link == NLink::ALL && this->wasVoice ? static_cast<int>(coder.CodeSymbol(0, NTables::LAG_STEPS, POWER)) : 0;
    if(step > 0)
    {
        frame.lag = this->lag + step - STEP_MIDDLE;
    }
    else
    {
        const int width = static_cast<int>(this->rate / THOUSAND / 2);
        const std::span<const quint8> fine = this->rate == HIGH_RATE ? std::span<const quint8>(NTables::EIGHT) : this->rate == LOW_RATE ? std::span<const quint8>(NTables::FOUR)
                                                                                                                                        : std::span<const quint8>(NTables::SIX);
        frame.lag = static_cast<int>(coder.CodeSymbol(0, NTables::LAGS, POWER)) * width;
        frame.lag += static_cast<int>(coder.CodeSymbol(0, fine, POWER));
    }
    this->lag = frame.lag;

    const bool isLong = this->partCount == MAX_PARTS;
    std::span<const quint8> curves = isLong ? std::span<const quint8>(NTables::HIGH_CURVES) : std::span<const quint8>(NTables::HIGH_SHORT_CURVES);
    if(this->rate == LOW_RATE)
    {
        curves = isLong ? std::span<const quint8>(NTables::LOW_CURVES) : std::span<const quint8>(NTables::LOW_SHORT_CURVES);
    }
    const std::array<std::span<const quint8>, 3> echoes{ NTables::ECHOES_0, NTables::ECHOES_1, NTables::ECHOES_2 };
    frame.curve = coder.CodeSymbol(0, curves, POWER);
    frame.echoKind = coder.CodeSymbol(0, NTables::ECHO_KINDS, POWER);
    for(size_t part = 0; part < this->partCount; part++)
    {
        frame.echoes[part] = coder.CodeSymbol(0, echoes[frame.echoKind], POWER);
    }
    frame.echoScale = link == NLink::NONE ? coder.CodeSymbol(0, NTables::ECHO_SCALES, POWER) : 0;
}

// Reads how many pulses each block has, where they lie, and then their low bits and their signs.
void NVoiceChannel::ReadPulses(NOpusCoder& coder, NFrame& frame) const
{
    constexpr unsigned POWER = NTables::POWER;
    constexpr size_t MANY = 17; // The pulses lose a bit, and there is another sum.
    constexpr size_t MAX_BITS = 10;
    constexpr size_t SIGN_COUNT = 7;
    const std::array<std::span<const quint8>, 4> splits{ NTables::PULSE_SPLITS_0, NTables::PULSE_SPLITS_1, NTables::PULSE_SPLITS_2, NTables::PULSE_SPLITS_3 };
    const size_t blockCount = (GetFrameSize() + BLOCK_SIZE - 1) / BLOCK_SIZE;
    const size_t kind = static_cast<size_t>(frame.kind);
    const size_t pulseKind = coder.CodeSymbol(0, NTables::PULSE_KINDS[kind / 2], POWER);
    std::array<size_t, MAX_FRAME_SIZE / BLOCK_SIZE> sums{};
    std::array<size_t, MAX_FRAME_SIZE / BLOCK_SIZE> bits{};
    for(size_t block = 0; block < blockCount; block++)
    {
        sums[block] = coder.CodeSymbol(0, NTables::PULSE_SUMS[pulseKind], POWER);
        while(sums[block] == MANY)
        {
            bits[block]++;
            sums[block] = coder.CodeSymbol(0, std::span(NTables::PULSE_SUMS.back()).subspan(bits[block] == MAX_BITS ? 1 : 0), POWER);
        }
    }
    const std::span<int> pulses = frame.pulses;
    const auto split = [&coder, &splits](auto& self, std::span<int> part, int sum, size_t level) -> void
    {
        if(sum == 0)
        {
            return;
        }
        const size_t half = part.size() / 2;
        const int first = static_cast<int>(coder.CodeSymbol(0, splits[level].subspan(NTables::PULSE_SPLIT_STARTS[static_cast<size_t>(sum)]), POWER));
        if(half == 1)
        {
            part[0] = first;
            part[1] = sum - first;
            return;
        }
        self(self, part.first(half), first, level - 1);
        self(self, part.subspan(half), sum - first, level - 1);
    };
    for(size_t block = 0; block < blockCount; block++)
    {
        split(split, pulses.subspan(block * BLOCK_SIZE, BLOCK_SIZE), static_cast<int>(sums[block]), splits.size() - 1);
    }
    for(size_t block = 0; block < blockCount; block++)
    {
        for(int& pulse : pulses.subspan(block * BLOCK_SIZE, bits[block] > 0 ? BLOCK_SIZE : 0))
        {
            for(size_t bit = 0; bit < bits[block]; bit++)
            {
                pulse = pulse * 2 + static_cast<int>(coder.CodeSymbol(0, NTables::PULSE_BITS, POWER));
            }
        }
    }
    for(size_t block = 0; block < blockCount; block++)
    {
        const size_t chance = (kind * 2 + frame.offset) * SIGN_COUNT + std::min(sums[block], SIGN_COUNT - 1);
        const std::array<quint8, 2> signs{ NTables::SIGNS[chance], 0 };
        for(int& pulse : pulses.subspan(block * BLOCK_SIZE, BLOCK_SIZE))
        {
            if(pulse > 0 && coder.CodeSymbol(0, signs, POWER) == 0)
            {
                pulse = -pulse;
            }
        }
    }
}

std::array<qint32, NVoiceChannel::MAX_PARTS> NVoiceChannel::GetGains(const NFrame& frame, NLink link)
{
    constexpr int LARGEST_FALL = 16;
    constexpr int STEP_MIDDLE = 4;
    constexpr int LARGE_START = 8; // Steps above this, for a silent sound, count twice.
    constexpr qint32 START = 2090;
    constexpr qint32 SCALE = 1907825;
    std::array<qint32, MAX_PARTS> gains{};
    for(size_t part = 0; part < this->partCount; part++)
    {
        if(part == 0 && link != NLink::ALL)
        {
            this->gainIndex = std::max(frame.gains[0], this->gainIndex - LARGEST_FALL);
        }
        else
        {
            const int step = frame.gains[part] - STEP_MIDDLE;
            const int large = LARGE_START + this->gainIndex;
            this->gainIndex += step > large ? 2 * step - large : step;
        }
        this->gainIndex = std::clamp(this->gainIndex, 0, MAX_GAIN);
        gains[part] = GetPower(NMath::Multiply(SCALE, this->gainIndex) + START);
    }
    return gains;
}

// Samples between two waves
size_t NVoiceChannel::GetLag(const NFrame& frame, size_t part) const
{
    constexpr quint32 LEAST = 500; // parts of a second
    constexpr int LONGEST = 9;     // times the least one
    const bool isLong = this->partCount == MAX_PARTS;
    int step = isLong ? GetStep(NTables::HIGH_CURVE_STEPS, part, frame.curve) : GetStep(NTables::HIGH_SHORT_CURVE_STEPS, part, frame.curve);
    if(this->rate == LOW_RATE)
    {
        step = isLong ? GetStep(NTables::LOW_CURVE_STEPS, part, frame.curve) : GetStep(NTables::LOW_SHORT_CURVE_STEPS, part, frame.curve);
    }
    const int least = static_cast<int>(this->rate / LEAST);
    return static_cast<size_t>(std::clamp(least + frame.lag + step, least, least * LONGEST));
}

void NVoiceChannel::Make(const NFrame& frame, const std::array<qint32, MAX_PARTS>& gains, const std::array<NVoiceLines::NFilter, 2>& filters)
{
    constexpr quint32 FACTOR = 196314165;
    constexpr quint32 STEP = 907633515;
    constexpr quint32 SIGN = 0x80000000;
    constexpr qint32 NARROWER = 80 << 4;
    constexpr qint32 FULL = 1 << 16;
    const size_t size = GetFrameSize();
    const bool hasPulses = frame.offset < 2;
    const qint32 offset = hasPulses ? NTables::PULSE_OFFSETS[static_cast<size_t>(frame.kind) / 2][frame.offset] * 16 : 0;
    std::array<qint32, MAX_FRAME_SIZE> pulses{};
    quint32 seed = frame.seed;
    for(size_t index = 0; hasPulses && index < size; index++)
    {
        const int pulse = frame.pulses[index];
        seed = seed * FACTOR + STEP;
        const qint32 value = static_cast<qint32>(qint64{ pulse } * (1 << SAMPLE_BITS) - (pulse > 0 ? NARROWER : pulse < 0 ? -NARROWER
                                                                                                                          : 0) +
                                                 offset);
        pulses[index] = (seed & SIGN) != 0 ? static_cast<qint32>(-qint64{ value }) : value;
        seed += static_cast<quint32>(pulse);
    }

    const std::array<const std::array<qint8, ECHO_SIZE>*, 3> echoes{ NTables::ECHO_FILTERS_0.data(), NTables::ECHO_FILTERS_1.data(), NTables::ECHO_FILTERS_2.data() };
    std::array<qint32, MAX_FRAME_SIZE + NVoiceLines::MAX_ORDER> wide{};
    std::ranges::copy(this->last, wide.begin());
    for(size_t part = 0; part < this->partCount; part++)
    {
        const NVoiceLines::NFilter& filter = filters[part / 2];
        const size_t first = part * this->partSize;
        const qint32 change = gains[part] == this->gain ? FULL : NMath::Divide(this->gain, gains[part], 16);
        if(change != FULL)
        {
            for(qint32& value : std::span(wide).subspan(first, NVoiceLines::MAX_ORDER))
            {
                value = NMath::Multiply(value, change);
            }
        }
        this->gain = gains[part];
        if(frame.kind == NKind::VOICE)
        {
            const size_t lag = GetLag(frame, part);
            MakeEcho(frame, part, lag, filter, gains[part], change);
            const std::array<qint8, ECHO_SIZE>& echo = echoes[frame.echoKind][frame.echoes[part]];
            for(size_t index = first; index < first + this->partSize; index++)
            {
                constexpr int ECHO_SCALE = 1 << 7;
                qint64 sum = 2;
                const qint32* const from = this->source.data() + this->historySize + index - lag + ECHO_SIZE / 2;
                for(size_t place = 0; place < ECHO_SIZE; place++)
                {
                    sum += NMath::Multiply(*(from - place), echo[place] * ECHO_SCALE);
                }
                pulses[index] = static_cast<qint32>(pulses[index] + sum * 2);
                this->source[this->historySize + index] = static_cast<qint32>(qint64{ pulses[index] } * 2);
            }
        }
        const qint32 scale = gains[part] >> 6;
        for(size_t index = first; index < first + this->partSize; index++)
        {
            qint64 sum = static_cast<qint64>(this->order / 2);
            const qint32* const end = wide.data() + NVoiceLines::MAX_ORDER + index;
            for(size_t place = 0; place < this->order; place++)
            {
                sum += NMath::Multiply(*(end - 1 - place), filter[place]);
            }
            const qint32 value = NMath::Limit(qint64{ pulses[index] } + NMath::Limit(sum * 16));
            wide[NVoiceLines::MAX_ORDER + index] = value;
            this->sound[this->historySize + index] = NMath::LimitSample(NMath::Round(NMath::Multiply(value, scale), 8));
        }
    }
    std::copy_n(wide.begin() + static_cast<ptrdiff_t>(size), this->last.size(), this->last.begin());
}

// Finds what the last wave was before the filter.
void NVoiceChannel::MakeEcho(const NFrame& frame, size_t part, size_t lag, const NVoiceLines::NFilter& filter, qint32 gain, qint32 change)
{
    constexpr qint32 FULL = 1 << 16;
    constexpr int INVERSE_BITS = 47;
    constexpr unsigned BITS = 12;
    const size_t count = lag + ECHO_SIZE / 2;
    const size_t end = this->historySize + part * this->partSize;
    const std::span<qint32> wave = std::span(this->source).subspan(end - count, count);
    if(part != 0 && (part != 2 || frame.blend >= NO_BLEND))
    {
        if(change != FULL)
        {
            std::ranges::transform(wave, wave.begin(), [change](qint32 value)
                                   {
                                       return NMath::Multiply(value, change);
                                   });
        }
        return;
    }
    qint32 inverse = NMath::Invert(gain, INVERSE_BITS);
    if(part == 0)
    {
        inverse = static_cast<qint32>(qint64{ NMath::Multiply(inverse, NTables::ECHO_SCALE_VALUES[frame.echoScale]) } * 4);
    }
    for(size_t index = 0; index < count; index++)
    {
        const qint16* const sample = this->sound.data() + end - count + index;
        qint64 sum = 0;
        for(size_t place = 0; place < this->order; place++)
        {
            sum += qint64{ *(sample - 1 - place) } * filter[place];
        }
        const qint32 rest = static_cast<qint32>((qint64{ *sample } << BITS) - sum);
        wave[index] = NMath::Multiply(inverse, NMath::LimitSample(NMath::Round(rest, BITS)));
    }
}

}
