#include "NFlacFrame.h"

#include "NArchiveError.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LEFT_AND_SIDE = 8;
constexpr quint32 SIDE_AND_RIGHT = 9;
constexpr quint32 MIDDLE_AND_SIDE = 10;
constexpr size_t MAX_ORDER = 32;

using NSpan = std::span<qint64>;

[[nodiscard]] quint8 AddToCrc(quint8 crc, quint32 value)
{
    constexpr quint8 POLYNOMIAL = 0x07;
    crc ^= static_cast<quint8>(value);
    for(int bit = 0; bit < 8; bit++)
    {
        crc = static_cast<quint8>((crc & 0x80) != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1);
    }
    return crc;
}

[[nodiscard]] consteval std::array<quint16, 256> MakeCrcTable()
{
    constexpr quint16 POLYNOMIAL = 0x8005;
    std::array<quint16, 256> table{};
    for(size_t index = 0; index < table.size(); index++)
    {
        quint16 crc = static_cast<quint16>(index << 8);
        for(int bit = 0; bit < 8; bit++)
        {
            crc = static_cast<quint16>((crc & 0x8000) != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1);
        }
        table[index] = crc;
    }
    return table;
}

// size: up to 33, because the difference of two channels needs one more bit
[[nodiscard]] qint64 ReadSigned(NMsbBitReader& bits, unsigned size)
{
    constexpr unsigned HALF = 16;
    quint64 value = 0;
    if(size > HALF)
    {
        value = static_cast<quint64>(bits.Read(size - HALF)) << HALF;
        value |= bits.Read(HALF);
    }
    else
    {
        value = bits.Read(size);
    }
    return size == 0 ? 0 : static_cast<qint64>(value << (64 - size)) >> (64 - size);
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
void ReadResidual(NMsbBitReader& bits, NSpan samples, size_t order)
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
        for(qint64& sample : samples.subspan(start, partitionSize).subspan(start == 0 ? order : 0))
        {
            if(isPlain)
            {
                sample = ReadSigned(bits, plainBits);
            }
            else
            {
                const quint64 high = ReadZeros(bits);
                const quint64 value = high << parameter | bits.Read(parameter); // Predict checks if it is too large
                sample = static_cast<qint64>(value >> 1) ^ -static_cast<qint64>(value & 1);
            }
        }
        bits.CheckEnd();
    }
}

// Adds the prediction to the samples. factors: for the oldest sample first
template <size_t ORDER>
void Predict(NSpan samples, const std::array<qint64, MAX_ORDER>& factors, unsigned shift)
{
    quint64 checked = 0;
    for(size_t index = ORDER; index < samples.size(); index++)
    {
        const qint64* const past = samples.data() + index - ORDER;
        qint64 sum = 0;
        for(size_t back = 0; back < ORDER; back++)
        {
            sum += factors[back] * past[back];
        }
        // Only broken data gets this far away from real samples. This also keeps the sums small enough.
        constexpr qint64 LIMIT = 1LL << 33;
        const qint64 sample = samples[index] + (sum >> shift);
        checked |= static_cast<quint64>(sample + LIMIT);
        samples[index] = std::clamp(sample, -LIMIT, LIMIT - 1);
    }
    constexpr quint64 ALLOWED = (1ULL << 34) - 1;
    if((checked & ~ALLOWED) != 0)
    {
        ThrowDamaged();
    }
}

template <size_t... ORDERS>
void PredictAny(std::index_sequence<ORDERS...>, NSpan samples, const std::array<qint64, MAX_ORDER>& factors, size_t order, unsigned shift)
{
    using NPredict = void (*)(NSpan, const std::array<qint64, MAX_ORDER>&, unsigned);
    static constexpr std::array<NPredict, sizeof...(ORDERS)> TABLE{ &Predict<ORDERS>... };
    TABLE[order](samples, factors, shift);
}

void ReadPredicted(NMsbBitReader& bits, NSpan samples, unsigned sampleBits, size_t order, bool isFixed)
{
    static constexpr std::array<std::array<qint64, 4>, 5> FIXED_FACTORS{ { {}, { 1 }, { -1, 2 }, { 1, -3, 3 }, { -1, 4, -6, 4 } } };
    if(order > samples.size())
    {
        ThrowDamaged();
    }
    for(size_t index = 0; index < order; index++)
    {
        samples[index] = ReadSigned(bits, sampleBits);
    }
    std::array<qint64, MAX_ORDER> factors{};
    qint64 shift = 0;
    if(isFixed)
    {
        std::ranges::copy(FIXED_FACTORS[order], factors.begin());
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
            factors[order - index - 1] = ReadSigned(bits, factorBits);
        }
    }
    ReadResidual(bits, samples, order);
    PredictAny(std::make_index_sequence<MAX_ORDER + 1>(), samples, factors, order, static_cast<unsigned>(shift));
}

void ReadChannel(NMsbBitReader& bits, NSpan samples, unsigned sampleBits)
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
    if(kind == 0)
    {
        std::ranges::fill(samples, ReadSigned(bits, size));
    }
    else if(kind == PLAIN)
    {
        for(qint64& sample : samples)
        {
            sample = ReadSigned(bits, size);
        }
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
    if(wastedBits > 0)
    {
        for(qint64& sample : samples)
        {
            sample *= 1LL << wastedBits;
        }
    }
}

// What the code for the number of samples means. extraBits: how many bits at the end of the head hold the number
[[nodiscard]] size_t GetCount(quint32 code, unsigned& extraBits)
{
    constexpr size_t SMALLEST = 192;
    size_t count = 0;
    if(code == 1)
    {
        count = SMALLEST;
    }
    else if(code >= 2 && code <= 5)
    {
        count = size_t{ 576 } << (code - 2);
    }
    else if(code == 6 || code == 7)
    {
        extraBits = code == 6 ? 8 : 16;
    }
    else if(code >= 8)
    {
        count = size_t{ 256 } << (code - 8);
    }
    return count;
}

}

quint8 NFlacFrame::GetHeadCrc(std::span<const quint8> data)
{
    const quint8 crc = std::accumulate(data.begin(), data.end(), quint8{ 0 }, AddToCrc);
    return crc;
}

quint16 NFlacFrame::GetCrc(std::span<const quint8> data)
{
    static constexpr std::array<quint16, 256> TABLE = MakeCrcTable();
    quint16 crc = 0;
    for(const quint8 value : data)
    {
        crc = static_cast<quint16>(crc << 8 ^ TABLE[(crc >> 8 ^ value) & 0xFF]);
    }
    return crc;
}

std::optional<NFlacFrame::NHead> NFlacFrame::ReadHead(NMsbBitReader& bits)
{
    constexpr quint32 MARK = 0x7FFC; // with a reserved bit
    constexpr quint32 RATE_IN_8_BITS = 12;
    constexpr quint32 NO_RATE = 15;
    static constexpr std::array<unsigned, 8> SAMPLE_BITS{ 0, 8, 12, 1, 16, 20, 24, 32 };
    constexpr unsigned UNKNOWN_BITS = 1;
    quint8 crc = 0;
    const auto readByte = [&bits, &crc]
    {
        const quint32 value = bits.Read(8);
        crc = AddToCrc(crc, value);
        return value;
    };
    const quint32 mark = readByte() << 8;
    const quint32 start = mark | readByte();
    const quint32 codes = readByte();
    const quint32 layout = readByte();
    NHead head;
    head.isVariable = (start & 1) != 0;
    head.layout = layout >> 4;
    head.channels = head.layout < MAX_CHANNELS ? head.layout + 1 : 2;
    head.bits = SAMPLE_BITS[(layout >> 1) & 7];
    // The number is written like a letter in UTF-8.
    const quint8 first = static_cast<quint8>(readByte());
    const int size = std::countl_one(first);
    constexpr int MAX_SIZE = 7;
    if(start >> 1 != MARK || (codes & 0x0F) == NO_RATE || codes >> 4 == 0 || head.layout > MIDDLE_AND_SIDE || head.bits == UNKNOWN_BITS || size == 1 || size > MAX_SIZE)
    {
        return std::nullopt;
    }
    head.number = first & (0xFF >> std::min(size + 1, 8));
    for(int index = 1; index < size; index++)
    {
        head.number = head.number << 6 | (readByte() & 0x3F);
    }
    unsigned extraBits = 0;
    head.count = GetCount(codes >> 4, extraBits);
    if(extraBits > 0)
    {
        const quint32 high = extraBits > 8 ? readByte() << 8 : 0;
        head.count = (high | readByte()) + 1;
    }
    const quint32 rateCode = codes & 0x0F;
    if(rateCode >= RATE_IN_8_BITS)
    {
        static_cast<void>(readByte());
        if(rateCode > RATE_IN_8_BITS)
        {
            static_cast<void>(readByte());
        }
    }
    const quint8 expected = crc;
    const bool isValid = bits.Read(8) == expected || IS_FUZZING;
    return isValid ? std::optional(head) : std::nullopt;
}

void NFlacFrame::ReadBody(NMsbBitReader& bits, const NHead& head, unsigned fileBits, NSampleSource::NSamples& out)
{
    const unsigned sampleBits = head.bits == 0 ? fileBits : head.bits;
    for(unsigned channel = 0; channel < head.channels; channel++)
    {
        // The difference of both sides needs one more bit.
        const bool isSide = channel == 0 ? head.layout == SIDE_AND_RIGHT : head.layout == LEFT_AND_SIDE || head.layout == MIDDLE_AND_SIDE;
        this->channels[channel].resize(head.count);
        ReadChannel(bits, this->channels[channel], sampleBits + (isSide ? 1 : 0));
    }
    std::vector<qint64>& left = this->channels[0];
    std::vector<qint64>& right = this->channels[1];
    for(size_t index = 0; index < head.count && head.layout >= LEFT_AND_SIDE; index++)
    {
        if(head.layout == LEFT_AND_SIDE)
        {
            right[index] = left[index] - right[index];
        }
        else if(head.layout == SIDE_AND_RIGHT)
        {
            left[index] += right[index];
        }
        else
        {
            const qint64 side = right[index];
            const qint64 middle = left[index] * 2 + (side & 1);
            left[index] = (middle + side) >> 1;
            right[index] = (middle - side) >> 1;
        }
    }
    const size_t start = out.size();
    out.resize(start + head.count * head.channels);
    for(unsigned channel = 0; channel < head.channels; channel++)
    {
        qint32* pos = out.data() + start + channel;
        for(const qint64 sample : this->channels[channel])
        {
            *pos = static_cast<qint32>(sample);
            pos += head.channels;
        }
    }
    bits.AlignToByte();
}

}
