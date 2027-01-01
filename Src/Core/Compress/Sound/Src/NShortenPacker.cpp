#include "NShortenPacker.h"

#include "NLinearPrediction.h"

namespace NoAdZip
{

namespace
{

// Sizes of the numbers in the file
constexpr unsigned COMMAND_BITS = 2;
constexpr unsigned ENERGY_BITS = 3;
constexpr unsigned ORDER_BITS = 2;
constexpr unsigned FACTOR_BITS = 5;

enum NCommand : quint32
{
    PLAIN = 0,
    QUIT = 4,
    BLOCK_SIZE = 5,
    PREDICTED = 7,
    SILENCE = 8,
    TEXT = 9
};

[[nodiscard]] quint32 Fold(qint32 number)
{
    return static_cast<quint32>(number) << 1 ^ static_cast<quint32>(number >> 31);
}

}

NShortenPacker::NShortenPacker(const NSoundFormat& format, NPackLevel level, NByteSink& sink)
    : sink(sink)
    , zero(format.GetSampleSize() == 1 ? 0x80 : 0)
    , maxOrder(level == NPackLevel::FAST ? 0 : level == NPackLevel::NORMAL ? 8
                                                                           : NLinearPrediction::MAX_ORDER)
    , blockSize(level == NPackLevel::FAST ? 256 : 512)
    , pastCount(std::max<size_t>(3, this->maxOrder))
    , channels(format.channels)
    , window(NLinearPrediction::MakeWindow(this->blockSize, 1))
{
    constexpr quint32 MARK = 0x616A6B67;
    constexpr quint32 VERSION = 2;
    constexpr quint32 BYTES = 2; // samples without a sign
    constexpr quint32 WORDS = 5; // the lowest byte comes first
    for(NChannel& channel : this->channels)
    {
        channel.samples.resize(this->pastCount);
        channel.means.fill(this->zero);
    }
    this->bits.Write(MARK, 32);
    this->bits.Write(VERSION, 8);
    WriteLong(format.GetSampleSize() == 1 ? BYTES : WORDS);
    WriteLong(format.channels);
    WriteLong(static_cast<quint32>(this->blockSize));
    WriteLong(static_cast<quint32>(this->maxOrder));
    WriteLong(static_cast<quint32>(std::tuple_size_v<decltype(NChannel::means)>));
    WriteLong(0); // no extra bytes
}

size_t NShortenPacker::GetBlockSize() const
{
    return this->blockSize;
}

void NShortenPacker::WriteNumber(quint32 number, unsigned size)
{
    constexpr quint32 STEP = 32;
    quint32 zeros = number >> size;
    for(; zeros >= STEP; zeros -= STEP)
    {
        this->bits.Write(0, STEP);
    }
    this->bits.Write(1, zeros + 1);
    this->bits.Write(number & ((1U << size) - 1), size);
}

void NShortenPacker::WriteSigned(qint32 number, unsigned size)
{
    WriteNumber(Fold(number), size + 1);
}

void NShortenPacker::WriteLong(quint32 number)
{
    constexpr unsigned SIZE_BITS = 2;
    const unsigned size = static_cast<unsigned>(std::bit_width(number));
    WriteNumber(size, SIZE_BITS);
    WriteNumber(number, size);
}

void NShortenPacker::AddText(const QByteArray& text)
{
    constexpr unsigned TEXT_SIZE_BITS = 5;
    constexpr unsigned TEXT_BITS = 8;
    constexpr qsizetype MAX_SIZE = 256;
    for(qsizetype start = 0; start < text.size(); start += MAX_SIZE)
    {
        const QByteArray part = text.mid(start, MAX_SIZE);
        WriteNumber(TEXT, COMMAND_BITS);
        WriteNumber(static_cast<quint32>(part.size()), TEXT_SIZE_BITS);
        for(const char letter : part)
        {
            WriteNumber(static_cast<quint8>(letter), TEXT_BITS);
        }
    }
}

void NShortenPacker::AddBlock(std::span<const qint32> samples)
{
    const size_t count = samples.size() / this->channels.size();
    if(count != this->blockSize)
    {
        WriteNumber(BLOCK_SIZE, COMMAND_BITS);
        WriteLong(static_cast<quint32>(count));
    }
    for(size_t index = 0; index < this->channels.size(); index++)
    {
        NChannel& channel = this->channels[index];
        channel.samples.resize(this->pastCount);
        for(size_t pos = index; pos < samples.size(); pos += this->channels.size())
        {
            channel.samples.push_back(samples[pos] + this->zero);
        }
        AddChannel(channel);
    }
    Flush();
}

NShortenPacker::NPlan NShortenPacker::MakePlan(quint32 command, std::vector<qint32> factors, std::vector<quint32> numbers)
{
    constexpr unsigned MAX_SIZE = 24;
    NPlan plan;
    plan.command = command;
    const quint64 sum = std::accumulate(numbers.begin(), numbers.end(), quint64{ 0 });
    const unsigned guess = static_cast<unsigned>(std::bit_width(sum / std::max<size_t>(numbers.size(), 1)));
    plan.cost = std::numeric_limits<quint64>::max();
    for(unsigned bits = guess > 2 ? guess - 2 : 1; bits <= std::min(guess + 1, MAX_SIZE); bits++)
    {
        quint64 cost = numbers.size() * (bits + 1) + bits / (1U << ENERGY_BITS);
        for(const quint32 number : numbers)
        {
            cost += number >> bits;
        }
        if(cost < plan.cost)
        {
            plan.cost = cost;
            plan.bits = bits - 1; // one bit is for the sign
        }
    }
    for(const qint32 factor : factors)
    {
        plan.cost += (Fold(factor) >> (FACTOR_BITS + 1)) + FACTOR_BITS + 2;
    }
    plan.factors = std::move(factors);
    plan.numbers = std::move(numbers);
    return plan;
}

void NShortenPacker::TryFactors(std::span<const qint32> samples, qint32 mean, NPlan& best) const
{
    constexpr double ONE = 1 << FACTOR_BITS;
    constexpr quint32 ROUNDING = 1 << FACTOR_BITS;
    const std::span<const qint32> block = samples.subspan(this->pastCount);
    if(block.size() != this->blockSize)
    {
        return;
    }
    std::vector<qint32> level(samples.begin(), samples.end());
    for(qint32& sample : level)
    {
        sample -= mean;
    }
    const NLinearPrediction::NResult found = NLinearPrediction::Analyze(std::span(level).subspan(this->pastCount), this->window, this->maxOrder);
    for(size_t order = 2; order <= found.maxOrder; order += order < 4 ? 1 : 2)
    {
        std::vector<qint32> factors(order);
        bool isSmall = true;
        for(size_t index = 0; index < order; index++)
        {
            constexpr double MAX_FACTOR = 1024;
            const double factor = std::round(found.factors[order - 1][index] * ONE);
            isSmall = isSmall && std::abs(factor) < MAX_FACTOR;
            factors[index] = isSmall ? static_cast<qint32>(factor) : 0;
        }
        if(!isSmall)
        {
            continue;
        }
        std::vector<quint32> numbers(block.size());
        for(size_t index = 0; index < numbers.size(); index++)
        {
            const size_t pos = this->pastCount + index;
            quint32 sum = ROUNDING;
            for(size_t place = 0; place < order; place++)
            {
                sum += static_cast<quint32>(factors[place]) * static_cast<quint32>(level[pos - place - 1]);
            }
            numbers[index] = Fold(level[pos] - (static_cast<qint32>(sum) >> FACTOR_BITS));
        }
        NPlan plan = MakePlan(PREDICTED, std::move(factors), std::move(numbers));
        if(plan.cost < best.cost)
        {
            best = std::move(plan);
        }
    }
}

void NShortenPacker::AddChannel(NChannel& channel)
{
    const std::span<const qint32> block = std::span(std::as_const(channel.samples)).subspan(this->pastCount);
    const qint64 meanCount = static_cast<qint64>(channel.means.size());
    const qint32 mean = static_cast<qint32>(std::accumulate(channel.means.begin(), channel.means.end(), meanCount / 2) / meanCount);
    const bool isSilent = std::ranges::all_of(block, [](qint32 sample)
                                              {
                                                  return sample == 0;
                                              });
    if(isSilent)
    {
        WriteNumber(SILENCE, COMMAND_BITS);
    }
    else
    {
        // The first command has no prediction, and each of the next three looks at one sample more.
        constexpr size_t SIMPLE_COUNT = 4;
        std::array<std::vector<quint32>, SIMPLE_COUNT> numbers;
        for(size_t index = this->pastCount; index < channel.samples.size(); index++)
        {
            const std::array<qint32, SIMPLE_COUNT> past{ channel.samples[index], channel.samples[index - 1], channel.samples[index - 2], channel.samples[index - 3] };
            numbers[0].push_back(Fold(past[0] - mean));
            numbers[1].push_back(Fold(past[0] - past[1]));
            numbers[2].push_back(Fold(past[0] - 2 * past[1] + past[2]));
            numbers[3].push_back(Fold(past[0] - 3 * (past[1] - past[2]) - past[3]));
        }
        NPlan best;
        best.cost = std::numeric_limits<quint64>::max();
        for(size_t kind = 0; kind < SIMPLE_COUNT; kind++)
        {
            NPlan plan = MakePlan(PLAIN + static_cast<quint32>(kind), {}, std::move(numbers[kind]));
            if(plan.cost < best.cost)
            {
                best = std::move(plan);
            }
        }
        if(this->maxOrder > 0)
        {
            TryFactors(channel.samples, mean, best);
        }
        WriteNumber(best.command, COMMAND_BITS);
        WriteNumber(best.bits, ENERGY_BITS);
        if(best.command == PREDICTED)
        {
            WriteNumber(static_cast<quint32>(best.factors.size()), ORDER_BITS);
            for(const qint32 factor : best.factors)
            {
                WriteSigned(factor, FACTOR_BITS);
            }
        }
        for(const quint32 number : best.numbers)
        {
            WriteNumber(number, best.bits + 1);
        }
    }
    const qint64 count = static_cast<qint64>(block.size());
    const qint32 newMean = static_cast<qint32>(std::accumulate(block.begin(), block.end(), count / 2) / count);
    std::shift_left(channel.means.begin(), channel.means.end(), 1);
    channel.means.back() = newMean;
    std::shift_left(channel.samples.begin(), channel.samples.end(), static_cast<ptrdiff_t>(block.size()));
}

void NShortenPacker::Flush()
{
    const std::vector<quint8> bytes = this->bits.TakeBytes();
    this->sink.Write(bytes);
    this->written += bytes.size();
}

void NShortenPacker::Finish()
{
    constexpr quint64 HEAD_SIZE = 5; // the mark and the version
    constexpr quint64 WORD_SIZE = 4;
    WriteNumber(QUIT, COMMAND_BITS);
    this->bits.Align();
    Flush();
    while((this->written - HEAD_SIZE) % WORD_SIZE != 0)
    {
        this->bits.Write(0, 8);
        this->bits.Align();
        Flush();
    }
}

}
