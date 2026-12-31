#include "NFlacBlock.h"

#include "NArchiveError.h"
#include "NMemorySource.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHANNELS = 2;
constexpr unsigned SAMPLE_BITS = 16;

using NSamples = std::vector<qint64>;

[[nodiscard]] qint64 ReadSigned(NMsbBitReader& bits, unsigned size)
{
    qint64 value = 0;
    if(size > 0)
    {
        value = static_cast<qint64>(static_cast<quint64>(bits.Read(size)) << (64 - size)) >> (64 - size);
    }
    return value;
}

// The number of zeros before the next one
[[nodiscard]] quint32 ReadZeros(NMsbBitReader& bits)
{
    quint32 count = 0;
    while(true)
    {
        constexpr unsigned STEP = 32;
        bits.Fill();
        const quint32 next = bits.Peek(STEP);
        if(next != 0)
        {
            const unsigned zeros = static_cast<unsigned>(std::countl_zero(next));
            bits.Drop(zeros + 1);
            return count + zeros;
        }
        bits.Drop(STEP);
        bits.CheckEnd();
        count += STEP;
    }
}

// What the prediction got wrong. The first samples are there already.
void AddResidual(NMsbBitReader& bits, NSamples& samples, size_t order, const std::function<qint64(size_t index)>& predict)
{
    const unsigned kind = bits.Read(2);
    const unsigned parameterBits = kind == 0 ? 4 : 5;
    const quint32 partitionBits = bits.Read(4);
    const size_t partitionSize = samples.size() >> partitionBits;
    if(kind > 1 || partitionSize << partitionBits != samples.size() || partitionSize < order)
    {
        ThrowDamaged();
    }
    for(size_t start = 0; start < samples.size(); start += partitionSize)
    {
        const quint32 parameter = bits.Read(parameterBits);
        const bool isPlain = parameter == (1U << parameterBits) - 1;
        const unsigned plainBits = isPlain ? bits.Read(5) : 0;
        for(size_t index = std::max(start, order); index < start + partitionSize; index++)
        {
            qint64 residual = 0;
            if(isPlain)
            {
                residual = ReadSigned(bits, plainBits);
            }
            else
            {
                const quint64 high = ReadZeros(bits);
                const quint64 value = high << parameter | bits.Read(parameter);
                residual = static_cast<qint64>(value >> 1) ^ -static_cast<qint64>(value & 1);
            }
            samples[index] = predict(index) + residual;
            // Only broken data gets this far away from real samples.
            constexpr qint64 LIMIT = 1LL << 32;
            if(samples[index] > LIMIT || samples[index] < -LIMIT)
            {
                ThrowDamaged();
            }
        }
        bits.CheckEnd();
    }
}

void ReadPredicted(NMsbBitReader& bits, NSamples& samples, unsigned sampleBits, size_t order, bool isFixed)
{
    static constexpr std::array<std::array<qint64, 4>, 5> FIXED_FACTORS{ { { 0, 0, 0, 0 }, { 1, 0, 0, 0 }, { 2, -1, 0, 0 }, { 3, -3, 1, 0 }, { 4, -6, 4, -1 } } };
    if(order > samples.size())
    {
        ThrowDamaged();
    }
    for(size_t index = 0; index < order; index++)
    {
        samples[index] = ReadSigned(bits, sampleBits);
    }
    std::vector<qint64> factors;
    qint64 shift = 0;
    if(isFixed)
    {
        factors.assign(FIXED_FACTORS[order].begin(), FIXED_FACTORS[order].begin() + static_cast<ptrdiff_t>(order));
    }
    else
    {
        const unsigned factorBits = bits.Read(4) + 1;
        shift = ReadSigned(bits, 5);
        if(shift < 0)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < order; index++)
        {
            factors.push_back(ReadSigned(bits, factorBits));
        }
    }
    AddResidual(bits, samples, order, [&samples, &factors, shift](size_t index)
                {
                    qint64 sum = 0;
                    for(size_t back = 0; back < factors.size(); back++)
                    {
                        sum += factors[back] * samples[index - back - 1];
                    }
                    return sum >> shift;
                });
}

[[nodiscard]] NSamples ReadChannel(NMsbBitReader& bits, size_t count, unsigned sampleBits)
{
    constexpr quint32 PLAIN = 1;
    constexpr quint32 FIRST_FIXED = 8;
    constexpr quint32 LAST_FIXED = 12;
    constexpr quint32 FIRST_LINEAR = 32;
    const quint32 isReserved = bits.Read(1);
    const quint32 kind = bits.Read(6);
    unsigned wastedBits = 0;
    if(bits.Read(1) != 0)
    {
        wastedBits = ReadZeros(bits) + 1;
    }
    if(isReserved != 0 || wastedBits >= sampleBits)
    {
        ThrowDamaged();
    }
    const unsigned size = sampleBits - wastedBits;
    NSamples samples(count);
    if(kind == 0)
    {
        std::ranges::fill(samples, ReadSigned(bits, size));
    }
    else if(kind == PLAIN)
    {
        std::ranges::generate(samples, [&bits, size]
                              {
                                  const qint64 value = ReadSigned(bits, size);
                                  return value;
                              });
    }
    else if(kind >= FIRST_FIXED && kind <= LAST_FIXED)
    {
        ReadPredicted(bits, samples, size, kind - FIRST_FIXED, true);
    }
    else if(kind >= FIRST_LINEAR)
    {
        ReadPredicted(bits, samples, size, kind - FIRST_LINEAR + 1, false);
    }
    else
    {
        ThrowDamaged();
    }
    for(qint64& sample : samples)
    {
        sample *= 1LL << wastedBits;
    }
    return samples;
}

// Returns the number of samples on each side.
[[nodiscard]] size_t ReadBlockSize(NMsbBitReader& bits, quint32 code)
{
    constexpr size_t SMALLEST = 192;
    size_t size = 0;
    if(code == 1)
    {
        size = SMALLEST;
    }
    else if(code >= 2 && code <= 5)
    {
        size = size_t{ 576 } << (code - 2);
    }
    else if(code == 6)
    {
        size = bits.Read(8) + 1;
    }
    else if(code == 7)
    {
        size = bits.Read(16) + 1;
    }
    else if(code >= 8)
    {
        size = size_t{ 256 } << (code - 8);
    }
    return size;
}

void ReadFrame(NMsbBitReader& bits, std::vector<qint32>& out, size_t limit)
{
    constexpr quint32 MARK = 0x7FFC; // with a reserved bit
    constexpr quint32 LEFT_AND_SIDE = 8;
    constexpr quint32 SIDE_AND_RIGHT = 9;
    constexpr quint32 MIDDLE_AND_SIDE = 10;
    constexpr quint32 RATE_IN_8_BITS = 12;
    constexpr quint32 LAST_RATE = 14;
    if(bits.Read(15) != MARK)
    {
        ThrowDamaged();
    }
    static_cast<void>(bits.Read(1)); // whether the blocks can have different sizes
    const quint32 sizeCode = bits.Read(4);
    const quint32 rateCode = bits.Read(4);
    const quint32 channels = bits.Read(4);
    static_cast<void>(bits.Read(4)); // the size of a sample, which is always the same here
    // The number of the frame, in the form of UTF-8
    const quint32 first = bits.Read(8);
    const int size = std::countl_one(static_cast<quint8>(first));
    for(int index = 1; index < size; index++)
    {
        static_cast<void>(bits.Read(8));
    }
    const size_t count = ReadBlockSize(bits, sizeCode);
    if(rateCode >= RATE_IN_8_BITS && rateCode <= LAST_RATE)
    {
        static_cast<void>(bits.Read(rateCode == RATE_IN_8_BITS ? 8 : 16));
    }
    static_cast<void>(bits.Read(8)); // checksum
    const bool isKnown = channels == 1 || (channels >= LEFT_AND_SIDE && channels <= MIDDLE_AND_SIDE);
    if(!isKnown || count == 0 || count * CHANNELS > limit - out.size())
    {
        ThrowDamaged();
    }

    // The difference of both sides needs one more bit.
    NSamples left = ReadChannel(bits, count, SAMPLE_BITS + (channels == SIDE_AND_RIGHT ? 1 : 0));
    NSamples right = ReadChannel(bits, count, SAMPLE_BITS + (channels == LEFT_AND_SIDE || channels == MIDDLE_AND_SIDE ? 1 : 0));
    for(size_t index = 0; index < count; index++)
    {
        if(channels == LEFT_AND_SIDE)
        {
            right[index] = left[index] - right[index];
        }
        else if(channels == SIDE_AND_RIGHT)
        {
            left[index] += right[index];
        }
        else if(channels == MIDDLE_AND_SIDE)
        {
            const qint64 side = right[index];
            const qint64 middle = left[index] * 2 + (side & 1);
            left[index] = (middle + side) >> 1;
            right[index] = (middle - side) >> 1;
        }
        out.push_back(static_cast<qint32>(left[index]));
        out.push_back(static_cast<qint32>(right[index]));
    }
    bits.AlignToByte();
    static_cast<void>(bits.Read(16)); // checksum
}

}

NFlacBlock::NSound NFlacBlock::Unpack(std::span<const quint8> packed, size_t count)
{
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()))));
    NMsbBitReader bits(*input);
    NSound sound;
    sound.samples.reserve(count);
    while(sound.samples.size() < count)
    {
        ReadFrame(bits, sound.samples, count);
    }
    bits.AlignToByte();
    sound.packedSize = static_cast<size_t>(input->GetOffset());
    return sound;
}

}
