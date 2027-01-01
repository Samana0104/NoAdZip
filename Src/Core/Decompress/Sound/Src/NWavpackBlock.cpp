#include "NWavpackBlock.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NFuzzMode.h"
#include "NLsbBitReader.h"
#include "NMemorySource.h"
#include "NWavpackDsd.h"
#include "NWavpackModel.h"

namespace NoAdZip
{

namespace
{

using NSamples = NSampleSource::NSamples;
using NHead = NWavpackBlock::NHead;
using NPart = NWavpackBlock::NPart;

[[nodiscard]] qint32 ReadPower(NByteParser& parser)
{
    const qint32 power = NWavpackPower::Get(static_cast<qint16>(parser.ReadLe16()));
    return power;
}

// Reads the differences between the prediction and the samples.
class NNumberReader final
{
public:
    NNumberReader(const std::vector<NPart>& parts, const NHead& head, NLsbBitReader& bits)
        : flags(head.flags)
        , isMono((head.flags & (NWavpackBlock::MONO | NWavpackBlock::IS_COPIED)) != 0)
        , bits(bits)
    {
        const std::span<NChannel> used = std::span(this->channels).first(this->isMono ? 1 : 2);
        for(const NPart& part : parts)
        {
            NByteParser parser(part.data);
            if(part.kind == NWavpackBlock::SIZES)
            {
                for(NChannel& channel : used)
                {
                    std::ranges::generate(channel.medians.values, [&parser]
                                          {
                                              const quint32 median = static_cast<quint32>(ReadPower(parser));
                                              return median;
                                          });
                }
            }
            else if(part.kind == NWavpackBlock::PROFILE)
            {
                for(NChannel& channel : used)
                {
                    channel.level = (this->flags & NWavpackBlock::HAS_BITRATE) != 0 ? ReadPower(parser) : 0;
                }
                for(NChannel& channel : used)
                {
                    channel.bitrate = static_cast<quint32>(parser.ReadLe16()) << 16;
                }
                for(NChannel& channel : used)
                {
                    channel.bitrateStep = parser.GetLeft() == 0 ? 0 : static_cast<quint32>(ReadPower(parser));
                }
            }
        }
    }

    [[nodiscard]] qint32 Read(size_t index)
    {
        NChannel& channel = this->channels[index];
        const bool isQuiet = this->channels[0].medians.IsQuiet() && this->channels[1].medians.IsQuiet();
        if(isQuiet && !this->hasZero && !this->hasOne)
        {
            if(this->zeros > 0)
            {
                this->zeros--;
            }
            else
            {
                this->zeros = ReadCount();
                if(this->zeros > 0)
                {
                    this->channels[0].medians = {};
                    this->channels[1].medians = {};
                }
            }
            if(this->zeros > 0)
            {
                Decay(channel);
                return 0;
            }
        }

        // How far the number is above the usual ones. The code also holds a bit for the next number.
        quint32 steps = 0;
        if(this->hasZero)
        {
            this->hasZero = false;
        }
        else
        {
            constexpr quint32 LIMIT = 16;
            quint32 ones = ReadOnes(LIMIT + 1);
            if(ones > LIMIT)
            {
                ThrowDamaged();
            }
            if(ones == LIMIT)
            {
                ones += ReadCount();
            }
            steps = (ones >> 1) + (this->hasOne ? 1 : 0);
            this->hasOne = (ones & 1) != 0;
            this->hasZero = !this->hasOne;
        }
        if((this->flags & NWavpackBlock::HYBRID) != 0 && index == 0)
        {
            UpdateErrors();
        }

        quint32 low = 0;
        quint32 range = 0;
        const size_t level = std::min<quint32>(steps, 2);
        for(size_t place = 0; place < level; place++)
        {
            low += channel.medians.Get(place);
            channel.medians.Raise(place);
        }
        range = channel.medians.Get(level);
        if(steps > 2)
        {
            low += (steps - 2) * range;
            channel.medians.Raise(level);
        }
        else
        {
            channel.medians.Lower(level);
        }
        low &= std::numeric_limits<qint32>::max();
        quint32 high = std::max((low + range - 1) & std::numeric_limits<qint32>::max(), low);
        quint32 value = 0;
        if(channel.error == 0)
        {
            value = low + ReadBelow(high - low);
        }
        else
        {
            value = (high + low + 1) >> 1;
            while(high - low > channel.error)
            {
                if(this->bits.Read(1) != 0)
                {
                    low = value;
                }
                else
                {
                    high = value - 1;
                }
                value = (high + low + 1) >> 1;
            }
        }
        const bool isNegative = this->bits.Read(1) != 0;
        if((this->flags & NWavpackBlock::HAS_BITRATE) != 0)
        {
            Decay(channel);
            channel.level += NWavpackPower::GetLogarithm(value);
        }
        return static_cast<qint32>(isNegative ? ~value : value);
    }

private:
    static constexpr int LEVEL_SHIFT = 8;
    static constexpr qint32 LEVEL_ROUNDING = 1 << (LEVEL_SHIFT - 1);

    struct NChannel
    {
        NWavpackMedians medians;
        qint32 level = 0;  // usual size of the numbers
        quint32 error = 0; // that is allowed
        quint32 bitrate = 0;
        quint32 bitrateStep = 0;
    };

    static void Decay(NChannel& channel)
    {
        channel.level -= (channel.level + LEVEL_ROUNDING) >> LEVEL_SHIFT;
    }

    // Counts ones up to the first zero, which is dropped. Stops at the limit.
    [[nodiscard]] quint32 ReadOnes(quint32 limit)
    {
        this->bits.Fill();
        const quint32 ones = static_cast<quint32>(std::countr_one(this->bits.Peek(32)));
        const quint32 count = std::min(ones, limit);
        this->bits.Drop(count + (count < limit ? 1 : 0));
        return count;
    }

    // A number without a limit
    [[nodiscard]] quint32 ReadCount()
    {
        constexpr quint32 LIMIT = 32;
        const quint32 size = ReadOnes(LIMIT);
        if(size == LIMIT)
        {
            ThrowDamaged();
        }
        return size < 2 ? size : this->bits.Read(size - 1) | 1U << (size - 1);
    }

    // A number from 0 to last. The smaller ones take one bit less.
    [[nodiscard]] quint32 ReadBelow(quint32 last)
    {
        if(last == 0)
        {
            return 0;
        }
        const unsigned size = static_cast<unsigned>(std::bit_width(last));
        const quint32 shortCount = static_cast<quint32>((1ULL << size) - last - 1);
        quint32 value = this->bits.Read(size - 1);
        if(value >= shortCount)
        {
            value = value * 2 - shortCount + this->bits.Read(1);
        }
        return value;
    }

    void UpdateErrors()
    {
        const size_t count = this->isMono ? 1 : 2;
        std::array<int, 2> rates{};
        std::array<int, 2> levels{};
        for(size_t index = 0; index < count; index++)
        {
            NChannel& channel = this->channels[index];
            channel.bitrate += channel.bitrateStep;
            rates[index] = static_cast<qint32>(channel.bitrate) >> 16;
            levels[index] = (channel.level + LEVEL_ROUNDING) >> LEVEL_SHIFT;
        }
        if((this->flags & NWavpackBlock::HAS_BITRATE) == 0)
        {
            this->channels[0].error = static_cast<quint32>(NWavpackPower::Get(rates[0]));
            this->channels[1].error = static_cast<quint32>(NWavpackPower::Get(rates[1]));
            return;
        }
        if(!this->isMono && (this->flags & NWavpackBlock::HAS_BALANCE) != 0)
        {
            const int balance = (levels[1] - levels[0] + rates[1] + 1) >> 1;
            const int rate = rates[0];
            rates[0] = balance > rate ? 0 : -balance > rate ? rate * 2
                                                            : rate - balance;
            rates[1] = balance > rate ? rate * 2 : -balance > rate ? 0
                                                                   : rate + balance;
        }
        constexpr int ONE = 0x100;
        for(size_t index = 0; index < count; index++)
        {
            const int logarithm = levels[index] - rates[index] + ONE;
            this->channels[index].error = logarithm > 0 ? static_cast<quint32>(NWavpackPower::Get(logarithm)) : 0;
        }
    }

    quint32 flags;
    bool isMono;
    NLsbBitReader& bits;
    std::array<NChannel, 2> channels;
    quint32 zeros = 0; // that are left of a run
    bool hasOne = false;
    bool hasZero = false;
};

[[nodiscard]] std::vector<NWavpackPrediction> ReadPredictions(const std::vector<NPart>& parts, size_t channelCount)
{
    constexpr qsizetype MAX_COUNT = 16;
    std::vector<NWavpackPrediction> predictions; // the last one comes first
    for(const NPart& part : parts)
    {
        NByteParser parser(part.data);
        if(part.kind == NWavpackBlock::TERMS)
        {
            if(part.data.size() > MAX_COUNT)
            {
                ThrowDamaged();
            }
            predictions.clear();
            for(const char value : part.data)
            {
                const quint8 code = static_cast<quint8>(value);
                predictions.push_back({ (code & 0x1F) - 5, code >> 5 });
            }
        }
        else if(part.kind == NWavpackBlock::WEIGHTS || part.kind == NWavpackBlock::PAST_SAMPLES)
        {
            for(NWavpackPrediction& prediction : predictions)
            {
                if(parser.GetLeft() == 0)
                {
                    break; // the others start with zeros
                }
                if(part.kind == NWavpackBlock::WEIGHTS)
                {
                    prediction.ReadWeights(parser, channelCount);
                }
                else
                {
                    prediction.ReadPast(parser, channelCount);
                }
            }
        }
    }
    std::ranges::reverse(predictions);
    return predictions;
}

// Samples with more bits than the prediction can handle. Their end is stored in bits of its own.
void AddLargeEnd(NSamples& samples, const QByteArray& info, NLsbBitReader* extra)
{
    NByteParser parser(info);
    const unsigned stored = parser.ReadU8();
    const unsigned zeros = parser.ReadU8();
    const unsigned ones = parser.ReadU8();
    const unsigned copies = parser.ReadU8();
    constexpr unsigned MAX_BITS = 31;
    if(stored > MAX_BITS || zeros > MAX_BITS || ones > MAX_BITS || copies > MAX_BITS)
    {
        ThrowDamaged();
    }
    for(qint32& sample : samples)
    {
        quint32 value = static_cast<quint32>(sample);
        if(stored > 0)
        {
            value = value << stored | (extra == nullptr ? 0 : extra->Read(stored));
        }
        if(zeros > 0)
        {
            value <<= zeros;
        }
        else if(ones > 0)
        {
            value = ((value + 1) << ones) - 1;
        }
        else if(copies > 0) // of the lowest bit
        {
            value = ((value + (value & 1)) << copies) - (value & 1);
        }
        sample = static_cast<qint32>(value);
    }
}

// Turns whole numbers into the bits of floating point numbers.
class NFloatMaker final
{
public:
    NFloatMaker(const QByteArray& info, NLsbBitReader* extra)
        : extra(extra)
    {
        NByteParser parser(info);
        this->flags = parser.ReadU8();
        this->shift = parser.ReadU8();
        this->maxExponent = parser.ReadU8();
        if(this->shift >= MANTISSA_BITS + 1)
        {
            ThrowDamaged();
        }
    }

    [[nodiscard]] quint32 Make(qint32 sample)
    {
        return sample == 0 ? MakeZero() : MakeNumber(sample);
    }

private:
    static constexpr unsigned MANTISSA_BITS = 23;
    static constexpr quint32 HIDDEN_BIT = 1U << MANTISSA_BITS;
    static constexpr quint32 MANTISSA_MASK = HIDDEN_BIT - 1;
    static constexpr quint32 MAX_EXPONENT = 255; // not a number, or without an end

    enum NFlag
    {
        ENDS_WITH_ONES = 1,
        ENDS_WITH_SAME = 2, // a bit says if they are ones
        HAS_END = 4,
        HAS_ZEROS = 8, // very small numbers, which count as zero in the prediction
        HAS_NEGATIVE_ZEROS = 16
    };

    [[nodiscard]] quint32 MakeZero()
    {
        constexpr quint32 MIN_EXPONENT = 25;
        quint32 mantissa = 0;
        quint32 exponent = 0;
        quint32 sign = 0;
        if((this->flags & HAS_ZEROS) != 0 && this->extra != nullptr)
        {
            if(this->extra->Read(1) != 0)
            {
                mantissa = this->extra->Read(MANTISSA_BITS);
                exponent = this->maxExponent >= MIN_EXPONENT ? this->extra->Read(8) : 0;
                sign = this->extra->Read(1);
            }
            else if((this->flags & HAS_NEGATIVE_ZEROS) != 0)
            {
                sign = this->extra->Read(1);
            }
        }
        return sign << 31 | exponent << MANTISSA_BITS | mantissa;
    }

    [[nodiscard]] quint32 MakeNumber(qint32 sample)
    {
        const quint32 sign = sample < 0 ? 1 : 0;
        quint32 value = (sign != 0 ? 0U - static_cast<quint32>(sample) : static_cast<quint32>(sample)) << this->shift;
        quint32 exponent = this->maxExponent;
        if(value >= 2 * HIDDEN_BIT && this->extra != nullptr)
        {
            value = this->extra->Read(1) != 0 ? this->extra->Read(MANTISSA_BITS) : 0;
            exponent = MAX_EXPONENT;
        }
        else if(value >= 2 * HIDDEN_BIT) // too large because the file is lossy
        {
            while(value >= 2 * HIDDEN_BIT)
            {
                value >>= 1;
                exponent++;
            }
            exponent = std::min(exponent, MAX_EXPONENT);
        }
        else
        {
            unsigned added = 0;
            while(exponent > 0 && (value & HIDDEN_BIT) == 0)
            {
                exponent--;
                if(exponent > 0)
                {
                    added++;
                    value <<= 1;
                }
            }
            const quint32 ones = (1U << added) - 1;
            if(added > 0)
            {
                const bool hasOnes = (this->flags & ENDS_WITH_ONES) != 0 || ((this->flags & ENDS_WITH_SAME) != 0 && this->extra != nullptr && this->extra->Read(1) != 0);
                if(hasOnes)
                {
                    value |= ones;
                }
                else if((this->flags & HAS_END) != 0 && this->extra != nullptr)
                {
                    value |= this->extra->Read(added);
                }
            }
        }
        return sign << 31 | exponent << MANTISSA_BITS | (value & MANTISSA_MASK);
    }

    NLsbBitReader* extra;
    quint32 flags = 0;
    unsigned shift = 0;
    quint32 maxExponent = 0;
};

// Lossy samples can be a little larger than their size allows.
void ShiftAndLimit(NSamples& samples, const NHead& head)
{
    constexpr quint32 SHIFT_START = 13;
    const unsigned shift = head.flags >> SHIFT_START & 0x1F;
    const unsigned sampleBits = ((head.flags & NWavpackBlock::SAMPLE_SIZE_MASK) + 1) * 8;
    const qint64 limit = (1LL << (sampleBits - 1)) >> shift;
    const bool isLossy = (head.flags & NWavpackBlock::HYBRID) != 0;
    for(qint32& sample : samples)
    {
        const qint64 value = isLossy ? std::clamp<qint64>(sample, -limit, limit - 1) : sample;
        sample = static_cast<qint32>(static_cast<quint32>(value) << shift);
    }
}

}

std::optional<NWavpackBlock::NHead> NWavpackBlock::ReadHead(const QByteArray& data)
{
    constexpr quint16 FIRST_VERSION = 0x402;
    constexpr quint16 LAST_VERSION = 0x410;
    constexpr quint32 UNKNOWN = 0xFFFFFFFF;
    constexpr quint32 MAX_COUNT = 1024 * 1024;
    constexpr quint64 MAX_SIZE = 64 * 1024 * 1024;
    if(data.size() < HEAD_SIZE || !data.startsWith("wvpk"))
    {
        return std::nullopt;
    }
    NByteParser parser(data);
    parser.Skip(4);
    NHead head;
    head.size = quint64{ parser.ReadLe32() } + 8;
    head.version = parser.ReadLe16();
    const quint64 startHigh = parser.ReadU8();
    const quint64 totalHigh = parser.ReadU8();
    const quint32 total = parser.ReadLe32();
    head.start = startHigh << 32 | parser.ReadLe32();
    head.total = total == UNKNOWN ? std::nullopt : std::optional((totalHigh << 32) + total - totalHigh);
    head.count = parser.ReadLe32();
    head.flags = parser.ReadLe32();
    head.crc = parser.ReadLe32();
    const bool isValid = head.size >= static_cast<quint64>(HEAD_SIZE) && head.size <= MAX_SIZE && head.version >= FIRST_VERSION && head.version <= LAST_VERSION && head.count <= MAX_COUNT;
    return isValid ? std::optional(head) : std::nullopt;
}

std::vector<NWavpackBlock::NPart> NWavpackBlock::ReadParts(const QByteArray& block)
{
    constexpr quint8 KIND_MASK = 0x3F;
    constexpr quint8 IS_ODD = 0x40;
    constexpr quint8 HAS_LONG_SIZE = 0x80;
    std::vector<NPart> parts;
    NByteParser parser(block);
    parser.Skip(HEAD_SIZE);
    while(parser.GetLeft() >= 2)
    {
        const quint8 code = parser.ReadU8();
        quint32 size = parser.ReadU8();
        if((code & HAS_LONG_SIZE) != 0)
        {
            size |= static_cast<quint32>(parser.ReadLe16()) << 8;
        }
        size *= 2;
        NPart part;
        part.kind = code & KIND_MASK;
        part.data = parser.ReadBytes(size);
        if((code & IS_ODD) != 0 && size > 0)
        {
            part.data.chop(1);
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

NSampleSource::NSamples NWavpackBlock::Unpack(const QByteArray& block)
{
    const std::optional<NHead> found = ReadHead(block);
    if(!found)
    {
        ThrowDamaged();
    }
    const NHead& head = *found;
    const std::vector<NPart> parts = ReadParts(block);
    const auto find = [&parts](NPartKind kind)
    {
        const auto part = std::ranges::find(parts, kind, &NPart::kind);
        return part == parts.end() ? QByteArray() : part->data;
    };
    const auto check = [&head](quint32 crc)
    {
        if(crc != head.crc && !IS_FUZZING)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    };
    const size_t channelCount = (head.flags & (MONO | IS_COPIED)) != 0 ? 1 : 2;
    NSamples samples;
    if((head.flags & IS_DSD) != 0)
    {
        samples = NWavpackDsd::Unpack(find(DSD), head.count, channelCount);
        quint32 crc = ~0U;
        for(const qint32 sample : samples)
        {
            crc = crc * 3 + static_cast<quint32>(sample);
        }
        check(crc);
    }
    else
    {
        const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(find(BITS)));
        NLsbBitReader bits(*input);
        NNumberReader numbers(parts, head, bits);
        samples.resize(head.count * channelCount);
        for(size_t index = 0; index < samples.size(); index++)
        {
            samples[index] = numbers.Read(channelCount == 1 ? 0 : index & 1);
            constexpr size_t CHECK_STEP = 1024;
            if(index % CHECK_STEP == 0)
            {
                bits.CheckEnd();
            }
        }
        bits.CheckEnd();
        for(NWavpackPrediction& prediction : ReadPredictions(parts, channelCount))
        {
            prediction.Unpack(samples, channelCount);
        }
        if((head.flags & JOINT) != 0 && channelCount == 2)
        {
            for(size_t index = 0; index < samples.size(); index += 2)
            {
                const quint32 right = static_cast<quint32>(samples[index + 1]) - static_cast<quint32>(samples[index] >> 1);
                samples[index + 1] = static_cast<qint32>(right);
                samples[index] = static_cast<qint32>(static_cast<quint32>(samples[index]) + right);
            }
        }
        quint32 crc = ~0U;
        for(const qint32 sample : samples)
        {
            crc = crc * 3 + static_cast<quint32>(sample);
        }
        check(crc);

        constexpr qsizetype CRC_SIZE = 4;
        const QByteArray more = find(MORE_BITS);
        const NInputPtr moreInput = MakeInput(std::make_unique<NMemorySource>(more.mid(CRC_SIZE)));
        NLsbBitReader moreBits(*moreInput);
        NLsbBitReader* const extra = more.isEmpty() ? nullptr : &moreBits;
        if((head.flags & IS_FLOAT) != 0)
        {
            NFloatMaker maker(find(FLOAT_INFO), extra);
            for(qint32& sample : samples)
            {
                sample = static_cast<qint32>(maker.Make(sample));
            }
        }
        else
        {
            if((head.flags & IS_LARGE) != 0)
            {
                AddLargeEnd(samples, find(LARGE_INFO), extra);
            }
            ShiftAndLimit(samples, head);
        }
        moreBits.CheckEnd();
    }
    if((head.flags & IS_COPIED) != 0 && (head.flags & MONO) == 0)
    {
        NSamples both(samples.size() * 2);
        for(size_t index = 0; index < both.size(); index++)
        {
            both[index] = samples[index / 2];
        }
        samples = std::move(both);
    }
    return samples;
}

}
