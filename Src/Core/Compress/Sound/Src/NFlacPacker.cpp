#include "NFlacPacker.h"

#include "NFlacFrame.h"
#include "NLinearPrediction.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_RICE = 30;
constexpr unsigned MAX_SHORT_RICE = 14; // larger ones need 5 bits instead of 4
constexpr size_t MAX_FIXED_ORDER = 4;
constexpr unsigned KIND_BITS = 8; // at the start of each channel
constexpr unsigned MAX_WRITE_BITS = 32;

using NFactors = NLinearPrediction::NFactors;

void WriteSigned(NMsbBitWriter& bits, qint64 value, unsigned count)
{
    bits.Write(static_cast<quint32>(static_cast<quint64>(value) & ((1ULL << count) - 1)), count);
}

// Zeros, and then a one
void WriteZeros(NMsbBitWriter& bits, quint32 count)
{
    while(count >= MAX_WRITE_BITS)
    {
        bits.Write(0, MAX_WRITE_BITS);
        count -= MAX_WRITE_BITS;
    }
    bits.Write(1, count + 1);
}

// 0, -1, 1, -2, ... become 0, 1, 2, 3, ...
[[nodiscard]] quint32 Fold(qint32 value)
{
    return static_cast<quint32>(value) << 1 ^ static_cast<quint32>(value >> 31);
}

// What the prediction gets wrong. Returns false if a number does not fit.
template <size_t ORDER, typename TSum>
[[nodiscard]] bool GetErrors(std::span<const qint32> samples, const NFactors& factors, std::vector<qint32>& errors)
{
    std::array<TSum, ORDER> values{};
    std::copy_n(factors.values.begin(), ORDER, values.begin());
    std::ranges::reverse(values);
    bool isRight = true;
    errors.resize(samples.size() - ORDER);
    for(size_t index = ORDER; index < samples.size(); index++)
    {
        const qint32* const past = samples.data() + index - ORDER;
        TSum sum = 0;
        for(size_t place = 0; place < ORDER; place++)
        {
            sum += values[place] * past[place];
        }
        const qint64 error = samples[index] - static_cast<qint64>(sum >> factors.shift);
        isRight = isRight && std::abs(error) <= std::numeric_limits<qint32>::max();
        errors[index - ORDER] = static_cast<qint32>(error);
    }
    return isRight;
}

template <typename TSum, size_t... ORDERS>
[[nodiscard]] bool GetAnyErrors(std::index_sequence<ORDERS...>, std::span<const qint32> samples, const NFactors& factors, std::vector<qint32>& errors)
{
    using NGetErrors = bool (*)(std::span<const qint32>, const NFactors&, std::vector<qint32>&);
    static constexpr std::array<NGetErrors, sizeof...(ORDERS)> TABLE{ &GetErrors<ORDERS, TSum>... };
    const bool isRight = TABLE[factors.order](samples, factors, errors);
    return isRight;
}

[[nodiscard]] bool GetErrors(std::span<const qint32> samples, unsigned sampleBits, const NFactors& factors, std::vector<qint32>& errors)
{
    constexpr auto ORDERS = std::make_index_sequence<NLinearPrediction::MAX_ORDER + 1>();
    quint64 largest = 0;
    for(const qint32 factor : factors.values)
    {
        largest += static_cast<quint64>(std::abs(static_cast<qint64>(factor)));
    }
    // Short numbers are faster.
    const bool isShort = largest << (sampleBits - 1) <= static_cast<quint64>(std::numeric_limits<qint32>::max());
    const bool isRight = isShort ? GetAnyErrors<qint32>(ORDERS, samples, factors, errors) : GetAnyErrors<qint64>(ORDERS, samples, factors, errors);
    return isRight;
}

// How the errors are stored: in parts, each with its own usual size
struct NRicePlan
{
    std::vector<quint8> sizes;
    unsigned partitionBits = 0;
    bool isLong = false;
    quint64 bitCount = std::numeric_limits<quint64>::max();
};

[[nodiscard]] NRicePlan PlanRice(std::span<const qint32> errors, size_t order, unsigned maxPartitionBits, unsigned maxRice)
{
    struct NPart
    {
        std::array<quint64, MAX_RICE + 1> sums{}; // of the numbers without their lowest bits
        size_t count = 0;
    };
    constexpr unsigned HEAD_BITS = 6;
    const size_t blockSize = errors.size() + order;
    unsigned partitionBits = 0;
    while(partitionBits < maxPartitionBits && blockSize % (size_t{ 2 } << partitionBits) == 0 && blockSize >> (partitionBits + 1) > order)
    {
        partitionBits++;
    }
    std::vector<quint32> folded(errors.size());
    std::ranges::transform(errors, folded.begin(), Fold);
    std::vector<NPart> parts(size_t{ 1 } << partitionBits);
    size_t start = 0;
    for(size_t index = 0; index < parts.size(); index++)
    {
        NPart& part = parts[index];
        part.count = (blockSize >> partitionBits) - (index == 0 ? order : 0);
        const std::span<const quint32> numbers = std::span(folded).subspan(start, part.count);
        for(unsigned size = 0; size <= maxRice; size++)
        {
            quint64 sum = 0;
            for(const quint32 number : numbers)
            {
                sum += number >> size;
            }
            part.sums[size] = sum;
            if(sum == 0)
            {
                break;
            }
        }
        start += part.count;
    }
    NRicePlan best;
    while(true)
    {
        NRicePlan plan;
        plan.partitionBits = partitionBits;
        plan.bitCount = HEAD_BITS;
        for(const NPart& part : parts)
        {
            quint64 smallest = std::numeric_limits<quint64>::max();
            quint8 size = 0;
            for(unsigned candidate = 0; candidate <= maxRice; candidate++)
            {
                const quint64 bitCount = part.sums[candidate] + part.count * (candidate + 1);
                if(bitCount < smallest)
                {
                    smallest = bitCount;
                    size = static_cast<quint8>(candidate);
                }
            }
            plan.sizes.push_back(size);
            plan.isLong = plan.isLong || size > MAX_SHORT_RICE;
            plan.bitCount += smallest;
        }
        plan.bitCount += parts.size() * (plan.isLong ? 5 : 4);
        if(plan.bitCount < best.bitCount)
        {
            best = std::move(plan);
        }
        if(partitionBits == 0)
        {
            break;
        }
        // Two parts become one.
        partitionBits--;
        for(size_t index = 0; index < parts.size() / 2; index++)
        {
            NPart joined = parts[index * 2];
            const NPart& second = parts[index * 2 + 1];
            std::ranges::transform(joined.sums, second.sums, joined.sums.begin(), std::plus());
            joined.count += second.count;
            parts[index] = joined;
        }
        parts.resize(parts.size() / 2);
    }
    return best;
}

void WriteRice(NMsbBitWriter& bits, std::span<const qint32> errors, size_t order, const NRicePlan& plan)
{
    const size_t partSize = (errors.size() + order) >> plan.partitionBits;
    bits.Write(plan.isLong ? 1 : 0, 2);
    bits.Write(plan.partitionBits, 4);
    size_t pos = 0;
    for(const quint8 size : plan.sizes)
    {
        const size_t count = partSize - (pos == 0 ? order : 0);
        bits.Write(size, plan.isLong ? 5 : 4);
        for(const qint32 error : errors.subspan(pos, count))
        {
            const quint32 number = Fold(error);
            WriteZeros(bits, number >> size);
            bits.Write(number & ((1U << size) - 1), size);
        }
        pos += count;
    }
}

// The bits of a factor that libFLAC uses for this length
[[nodiscard]] unsigned GetPrecision(size_t size, unsigned sampleBits)
{
    constexpr unsigned SHORT_BITS = 17;
    constexpr unsigned MOST = 15;
    const unsigned sizeBits = static_cast<unsigned>(std::bit_width(size));
    return sampleBits > SHORT_BITS ? MOST : std::clamp(sizeBits, 7U, 13U);
}

}

struct NFlacPacker::NChannelPlan
{
    enum class NKind
    {
        CONSTANT,
        PLAIN,
        FIXED,
        LINEAR
    };

    std::vector<qint32> samples; // without the zeros at the end of all samples
    unsigned bits = 0;           // of a sample
    unsigned wastedBits = 0;
    NKind kind = NKind::PLAIN;
    size_t order = 0;
    unsigned precision = 0;
    NFactors factors;
    std::vector<qint32> errors;
    NRicePlan rice;
    quint64 bitCount = 0;

    void Write(NMsbBitWriter& out) const
    {
        constexpr quint32 FIRST_FIXED = 8;
        constexpr quint32 FIRST_LINEAR = 32;
        quint32 code = this->kind == NKind::PLAIN ? 1 : 0;
        if(this->kind == NKind::FIXED)
        {
            code = FIRST_FIXED + static_cast<quint32>(this->order);
        }
        else if(this->kind == NKind::LINEAR)
        {
            code = FIRST_LINEAR + static_cast<quint32>(this->order) - 1;
        }
        out.Write(code << 1 | (this->wastedBits > 0 ? 1 : 0), KIND_BITS);
        if(this->wastedBits > 0)
        {
            WriteZeros(out, this->wastedBits - 1);
        }
        const size_t plainCount = this->kind == NKind::CONSTANT ? 1 : this->kind == NKind::PLAIN ? this->samples.size()
                                                                                                 : this->order;
        for(const qint32 sample : std::span(this->samples).first(plainCount))
        {
            WriteSigned(out, sample, this->bits);
        }
        if(this->kind == NKind::LINEAR)
        {
            out.Write(this->precision - 1, 4);
            out.Write(this->factors.shift, 5);
            for(const qint32 factor : std::span(this->factors.values).first(this->order))
            {
                WriteSigned(out, factor, this->precision);
            }
        }
        if(this->kind == NKind::FIXED || this->kind == NKind::LINEAR)
        {
            WriteRice(out, this->errors, this->order, this->rice);
        }
    }
};

NFlacPacker::NFlacPacker(const NSoundFormat& format, NPackLevel level)
    : format(format)
{
    constexpr size_t NORMAL_ORDER = 8;
    constexpr size_t BEST_ORDER = 12; // the most that simple players have to support
    constexpr size_t BEST_PIECES = 3;
    constexpr unsigned BEST_PARTITIONS = 8;
    this->maxOrder = level == NPackLevel::FAST ? 0 : level == NPackLevel::BEST ? BEST_ORDER
                                                                               : NORMAL_ORDER;
    this->pieceCount = level == NPackLevel::BEST ? BEST_PIECES : 1;
    this->partitionBits = level == NPackLevel::FAST ? 4 : level == NPackLevel::BEST ? BEST_PARTITIONS
                                                                                    : 6;
    this->windows = MakeWindows(BLOCK_SIZE);
}

// The sound can change inside of a block. A prediction that is made for one part can be the best for all of it.
std::vector<NFlacPacker::NWindow> NFlacPacker::MakeWindows(size_t size) const
{
    constexpr double SLOPES = 0.5;
    constexpr size_t MIN_PIECE = 64;
    std::vector<NWindow> made;
    for(size_t pieces = 1; pieces <= this->pieceCount && this->maxOrder > 0 && size / pieces >= MIN_PIECE; pieces++)
    {
        const size_t length = size / pieces;
        const std::vector<double> values = NLinearPrediction::MakeWindow(length, SLOPES);
        for(size_t piece = 0; piece < pieces; piece++)
        {
            made.push_back({ piece * length, values });
        }
    }
    return made;
}

NFlacPacker::NChannelPlan NFlacPacker::Plan(std::vector<qint32> samples, unsigned bits, std::span<const NWindow> windows) const
{
    using NKind = NChannelPlan::NKind;
    NChannelPlan plan;
    const quint32 used = std::accumulate(samples.begin(), samples.end(), 0U, [](quint32 sum, qint32 sample)
                                         {
                                             return sum | static_cast<quint32>(sample);
                                         });
    plan.wastedBits = used == 0 ? 0 : static_cast<unsigned>(std::countr_zero(used));
    for(qint32& sample : samples)
    {
        sample >>= plan.wastedBits;
    }
    plan.bits = bits - plan.wastedBits;
    plan.samples = std::move(samples);
    const size_t size = plan.samples.size();
    const bool isConstant = std::ranges::adjacent_find(plan.samples, std::not_equal_to()) == plan.samples.end();
    if(isConstant)
    {
        plan.kind = NKind::CONSTANT;
        plan.bitCount = KIND_BITS + plan.wastedBits + plan.bits;
        return plan;
    }
    plan.bitCount = KIND_BITS + plan.wastedBits + quint64{ plan.bits } * size;
    constexpr unsigned SHORT_BITS = 16;
    const unsigned maxRice = plan.bits > SHORT_BITS ? MAX_RICE : MAX_SHORT_RICE;
    const auto tryFactors = [this, &plan, maxRice, size](NKind kind, const NFactors& factors, unsigned precision)
    {
        constexpr unsigned SETUP_BITS = 9;
        std::vector<qint32> errors;
        if(factors.order >= size || !GetErrors(plan.samples, plan.bits, factors, errors))
        {
            return;
        }
        NRicePlan rice = PlanRice(errors, factors.order, this->partitionBits, maxRice);
        const quint64 bitCount = KIND_BITS + plan.wastedBits + plan.bits * factors.order + (kind == NKind::LINEAR ? SETUP_BITS + precision * factors.order : 0) + rice.bitCount;
        if(bitCount < plan.bitCount)
        {
            plan.kind = kind;
            plan.order = factors.order;
            plan.precision = precision;
            plan.factors = factors;
            plan.errors = std::move(errors);
            plan.rice = std::move(rice);
            plan.bitCount = bitCount;
        }
    };

    // The differences of neighbors, the differences of these, and so on
    static constexpr std::array<std::array<qint32, MAX_FIXED_ORDER>, MAX_FIXED_ORDER + 1> FIXED{ { {}, { 1 }, { 2, -1 }, { 3, -3, 1 }, { 4, -6, 4, -1 } } };
    std::array<double, MAX_FIXED_ORDER + 1> sums{};
    std::array<qint64, MAX_FIXED_ORDER + 1> last{};
    for(size_t index = 0; index < size; index++)
    {
        qint64 value = plan.samples[index];
        for(size_t order = 0; order <= MAX_FIXED_ORDER; order++)
        {
            sums[order] += index < MAX_FIXED_ORDER ? 0 : static_cast<double>(std::abs(value));
            value -= std::exchange(last[order], value);
        }
    }
    const size_t fixedOrder = static_cast<size_t>(std::ranges::min_element(sums) - sums.begin());
    NFactors fixed;
    fixed.order = fixedOrder;
    std::ranges::copy(FIXED[fixedOrder], fixed.values.begin());
    tryFactors(NKind::FIXED, fixed, 0);

    const unsigned precision = GetPrecision(size, plan.bits);
    for(const NWindow& window : windows)
    {
        const std::span<const qint32> part = std::span(plan.samples).subspan(window.start, window.values.size());
        const NLinearPrediction::NResult result = NLinearPrediction::Analyze(part, window.values, this->maxOrder);
        // Guesses how many bits each order needs.
        double smallest = std::numeric_limits<double>::max();
        size_t order = 0;
        const double scale = 0.5 * std::numbers::ln2 * std::numbers::ln2 / static_cast<double>(part.size());
        for(size_t candidate = 1; candidate <= result.maxOrder; candidate++)
        {
            const double perSample = std::max(0.0, 0.5 * std::log2(std::max(result.errors[candidate - 1] * scale, 1e-9)));
            const double total = perSample * static_cast<double>(size - candidate) + static_cast<double>(candidate * (precision + plan.bits));
            if(total < smallest)
            {
                smallest = total;
                order = candidate;
            }
        }
        constexpr unsigned MAX_SHIFT = 15;
        const std::optional<NFactors> factors = order == 0 ? std::nullopt : NLinearPrediction::Round(result, order, precision, MAX_SHIFT);
        if(factors)
        {
            tryFactors(NKind::LINEAR, *factors, precision);
        }
    }
    return plan;
}

std::vector<quint8> NFlacPacker::Pack(std::span<const qint32> samples, quint64 number) const
{
    constexpr quint32 LEFT_AND_SIDE = 8;
    constexpr quint32 SIDE_AND_RIGHT = 9;
    constexpr quint32 MIDDLE_AND_SIDE = 10;
    constexpr unsigned MOST_BITS = 32;
    const unsigned bits = this->format.GetSampleSize() * 8;
    const size_t channelCount = this->format.channels;
    const size_t size = samples.size() / channelCount;
    const std::vector<NWindow> ownWindows = size == BLOCK_SIZE ? std::vector<NWindow>() : MakeWindows(size);
    const std::span<const NWindow> used = size == BLOCK_SIZE ? this->windows : ownWindows;
    std::vector<NChannelPlan> plans;
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        std::vector<qint32> values(size);
        for(size_t index = 0; index < size; index++)
        {
            values[index] = samples[index * channelCount + channel];
        }
        plans.push_back(Plan(std::move(values), bits, used));
    }
    quint32 layout = static_cast<quint32>(channelCount) - 1;
    if(channelCount == 2 && bits < MOST_BITS)
    {
        std::vector<qint32> middle(size);
        std::vector<qint32> side(size);
        for(size_t index = 0; index < size; index++)
        {
            const qint32 left = samples[index * 2];
            const qint32 right = samples[index * 2 + 1];
            middle[index] = (left + right) >> 1;
            side[index] = left - right;
        }
        plans.push_back(Plan(std::move(middle), bits, used));
        plans.push_back(Plan(std::move(side), bits + 1, used));
        struct NPair
        {
            quint32 layout;
            size_t first;
            size_t second;
        };
        static constexpr std::array PAIRS{ NPair{ 1, 0, 1 }, NPair{ LEFT_AND_SIDE, 0, 3 }, NPair{ SIDE_AND_RIGHT, 3, 1 }, NPair{ MIDDLE_AND_SIDE, 2, 3 } };
        const NPair best = std::ranges::min(PAIRS, {}, [&plans](const NPair& pair)
                                            {
                                                return plans[pair.first].bitCount + plans[pair.second].bitCount;
                                            });
        layout = best.layout;
        std::vector<NChannelPlan> chosen;
        chosen.push_back(std::move(plans[best.first]));
        chosen.push_back(std::move(plans[best.second]));
        plans = std::move(chosen);
    }

    constexpr quint32 MARK = 0xFFF8; // all blocks have the same size
    constexpr quint32 FULL_BLOCK = 12;
    constexpr quint32 SIZE_IN_16_BITS = 7;
    static constexpr std::array<quint32, 12> RATES{ 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
    static constexpr std::array<quint32, 5> SIZE_CODES{ 0, 1, 4, 6, 7 }; // for the bytes of a sample
    const auto rate = std::ranges::find(RATES, this->format.rate);
    NMsbBitWriter head;
    head.Write(MARK, 16);
    head.Write(size == BLOCK_SIZE ? FULL_BLOCK : SIZE_IN_16_BITS, 4);
    head.Write(rate == RATES.end() ? 0 : static_cast<quint32>(rate - RATES.begin()), 4);
    head.Write(layout, 4);
    head.Write(SIZE_CODES[this->format.GetSampleSize()] << 1, 4);
    // The number is written like a letter in UTF-8.
    constexpr quint64 ONE_BYTE_LIMIT = 0x80;
    if(number < ONE_BYTE_LIMIT)
    {
        head.Write(static_cast<quint32>(number), 8);
    }
    else
    {
        const int bitCount = std::bit_width(number);
        const int more = (bitCount - 2) / 5; // bytes behind the first one
        head.Write(static_cast<quint32>((0xFF00 >> (more + 1) & 0xFF) | number >> (more * 6)), 8);
        for(int index = more - 1; index >= 0; index--)
        {
            head.Write(0x80 | static_cast<quint32>(number >> (index * 6) & 0x3F), 8);
        }
    }
    if(size != BLOCK_SIZE)
    {
        head.Write(static_cast<quint32>(size) - 1, 16);
    }
    head.Align();
    std::vector<quint8> bytes = head.TakeBytes();
    bytes.push_back(NFlacFrame::GetHeadCrc(bytes));
    NMsbBitWriter body;
    for(const NChannelPlan& plan : plans)
    {
        plan.Write(body);
    }
    body.Align();
    const std::vector<quint8> packed = body.TakeBytes();
    bytes.insert(bytes.end(), packed.begin(), packed.end());
    const quint16 crc = NFlacFrame::GetCrc(bytes);
    bytes.push_back(static_cast<quint8>(crc >> 8));
    bytes.push_back(static_cast<quint8>(crc));
    return bytes;
}

}
