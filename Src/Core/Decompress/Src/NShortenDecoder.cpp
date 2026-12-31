#include "NShortenDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

// Sizes of the numbers in the file
constexpr unsigned COMMAND_BITS = 2;
constexpr unsigned ENERGY_BITS = 3;
constexpr unsigned SHIFT_BITS = 2;
constexpr unsigned ORDER_BITS = 2;
constexpr unsigned FACTOR_BITS = 5;
constexpr unsigned MAX_BITS = 32;
constexpr quint32 MAX_BLOCK_SIZE = 65536;

enum NCommand : quint32
{
    PLAIN = 0,
    LINE_1,
    LINE_2,
    LINE_3,
    QUIT,
    BLOCK_SIZE,
    SHIFT,
    PREDICTED,
    SILENCE,
    TEXT
};

}

NShortenDecoder::NShortenDecoder(NSourcePtr source)
    : input(MakeInput(std::move(source)))
    , bits(*this->input)
{
    ReadHead();
}

size_t NShortenDecoder::Read(quint8* out, size_t size)
{
    if(this->position == this->buffer.size())
    {
        this->buffer.clear();
        this->position = 0;
        while(this->buffer.empty() && !this->isAtEnd)
        {
            this->isAtEnd = !ReadCommand();
        }
    }
    const size_t count = std::min(size, this->buffer.size() - this->position);
    std::copy_n(this->buffer.begin() + static_cast<ptrdiff_t>(this->position), count, out);
    this->position += count;
    return count;
}

quint32 NShortenDecoder::ReadNumber(unsigned size)
{
    quint32 top = 0;
    unsigned zeros = 0;
    do
    {
        this->bits.Fill();
        zeros = std::min(static_cast<unsigned>(std::countl_zero(this->bits.GetBits())), NMsbBitReader::MIN_BITS - 1);
        this->bits.Drop(zeros);
        top += zeros;
        if(zeros == NMsbBitReader::MIN_BITS - 1)
        {
            this->bits.CheckEnd();
        }
    } while(zeros == NMsbBitReader::MIN_BITS - 1);
    this->bits.Fill();
    this->bits.Drop(1);
    if(size > MAX_BITS)
    {
        ThrowDamaged();
    }
    const quint32 low = this->bits.Read(size);
    return (size == MAX_BITS ? 0 : top << size) | low;
}

qint32 NShortenDecoder::ReadSigned(unsigned size)
{
    const quint32 number = ReadNumber(size + 1);
    const quint32 value = (number & 1) != 0 ? ~(number >> 1) : number >> 1;
    return static_cast<qint32>(value);
}

quint32 NShortenDecoder::ReadLong()
{
    constexpr unsigned SIZE_BITS = 2;
    const quint32 number = ReadNumber(ReadNumber(SIZE_BITS));
    return number;
}

void NShortenDecoder::ReadHead()
{
    constexpr int MAX_VERSION = 3;
    constexpr unsigned OLD_KIND_BITS = 4;
    constexpr quint32 OLD_BLOCK_SIZE = 256;
    constexpr unsigned SKIPPED_BITS = 7;
    constexpr quint32 MAX_CHANNELS = 64;
    constexpr quint32 MAX_ORDER = 1024;
    constexpr quint32 MAX_MEANS = 32768;
    constexpr size_t MIN_PAST = 3;
    // The kinds of samples: with and without a sign, and with the highest or the lowest byte first
    constexpr quint32 FIRST_BYTE_KIND = 1;
    constexpr quint32 UNSIGNED_BYTE = 2;
    constexpr quint32 BIG = 3;
    constexpr quint32 UNSIGNED_BIG = 4;
    constexpr quint32 UNSIGNED_LITTLE = 6;
    constexpr qint32 BYTE_ZERO = 0x80;
    constexpr qint32 ZERO = 0x8000;
    const quint32 mark = this->bits.Read(MAX_BITS);
    this->version = static_cast<int>(this->bits.Read(8));
    if(mark != 0x616A6B67 || this->version > MAX_VERSION)
    {
        ThrowDamaged();
    }
    const bool isOld = this->version == 0;
    const quint32 kind = isOld ? ReadNumber(OLD_KIND_BITS) : ReadLong();
    const quint32 channelCount = isOld ? ReadNumber(0) : ReadLong();
    const quint32 size = isOld ? OLD_BLOCK_SIZE : ReadLong();
    this->maxOrder = isOld ? 0 : ReadLong();
    const quint32 meanCount = isOld ? 0 : ReadLong();
    for(quint32 skipped = isOld ? 0 : ReadLong(); skipped > 0; skipped--)
    {
        static_cast<void>(ReadNumber(SKIPPED_BITS));
        this->bits.CheckEnd();
    }
    if(kind < FIRST_BYTE_KIND || kind > UNSIGNED_LITTLE)
    {
        ThrowUnsupported(QStringLiteral("SHN %1").arg(kind));
    }
    if(channelCount == 0 || channelCount > MAX_CHANNELS || size == 0 || size > MAX_BLOCK_SIZE || this->maxOrder > MAX_ORDER || meanCount > MAX_MEANS)
    {
        ThrowDamaged();
    }
    this->sampleSize = kind <= UNSIGNED_BYTE ? 1 : 2;
    this->isBigEndian = kind == BIG || kind == UNSIGNED_BIG;
    this->zero = kind == UNSIGNED_BYTE ? BYTE_ZERO : kind == UNSIGNED_BIG || kind == UNSIGNED_LITTLE ? ZERO
                                                                                                     : 0;
    this->blockSize = size;
    this->pastCount = std::max<size_t>(MIN_PAST, this->maxOrder);
    this->channels.resize(channelCount);
    for(NChannel& item : this->channels)
    {
        item.samples.resize(this->pastCount + size);
        item.means.assign(std::max<size_t>(meanCount, 1), this->zero);
    }
    this->hasMeans = meanCount > 0;
}

bool NShortenDecoder::ReadCommand()
{
    constexpr unsigned TEXT_SIZE_BITS = 5;
    constexpr unsigned TEXT_BITS = 8;
    constexpr unsigned MAX_SHIFT = 31;
    const quint32 command = ReadNumber(COMMAND_BITS);
    this->bits.CheckEnd();
    switch(command)
    {
    case QUIT:
        return false;
    case BLOCK_SIZE:
    {
        const quint32 size = this->version == 0 ? ReadNumber(static_cast<unsigned>(std::bit_width(this->blockSize)) - 1) : ReadLong();
        if(size == 0 || size > MAX_BLOCK_SIZE || this->channel != 0)
        {
            ThrowDamaged();
        }
        this->blockSize = size;
        for(NChannel& item : this->channels)
        {
            item.samples.resize(this->pastCount + size);
        }
        break;
    }
    case SHIFT:
        this->shift = ReadNumber(SHIFT_BITS);
        if(this->shift > MAX_SHIFT)
        {
            ThrowDamaged();
        }
        break;
    case TEXT:
        for(quint32 left = ReadNumber(TEXT_SIZE_BITS); left > 0; left--)
        {
            this->buffer.push_back(static_cast<quint8>(ReadNumber(TEXT_BITS)));
            this->bits.CheckEnd();
        }
        break;
    case PLAIN:
    case LINE_1:
    case LINE_2:
    case LINE_3:
    case PREDICTED:
    case SILENCE:
        ReadBlock(command);
        break;
    default:
        ThrowDamaged();
    }
    return true;
}

qint32 NShortenDecoder::GetMean(const NChannel& channel) const
{
    const qint64 count = static_cast<qint64>(channel.means.size());
    if(!this->hasMeans)
    {
        return channel.means.front();
    }
    const qint64 sum = std::accumulate(channel.means.begin(), channel.means.end(), this->version < 2 ? qint64{ 0 } : count / 2);
    const qint64 mean = sum / count;
    return static_cast<qint32>(this->version < 2 ? mean : mean >> this->shift);
}

void NShortenDecoder::ReadBlock(quint32 kind)
{
    NChannel& item = this->channels[this->channel];
    std::vector<qint32>& samples = item.samples;
    const qint32 mean = GetMean(item);
    // The numbers of damaged files overflow, which is only defined for numbers without a sign.
    const auto past = [&samples](size_t index, size_t distance)
    {
        return static_cast<quint32>(samples[index - distance]);
    };
    unsigned size = 0;
    if(kind != SILENCE)
    {
        size = ReadNumber(ENERGY_BITS);
        size -= this->version == 0 && size > 0 ? 1 : 0; // the oldest version counted in another way
        if(size >= MAX_BITS)
        {
            ThrowDamaged();
        }
    }
    const size_t end = this->pastCount + this->blockSize;
    if(kind == PREDICTED)
    {
        ReadPredicted(samples, mean, size);
    }
    for(size_t index = this->pastCount; index < end && kind != PREDICTED; index++)
    {
        const quint32 read = kind == SILENCE ? 0 : static_cast<quint32>(ReadSigned(size));
        quint32 predicted = 0;
        switch(kind)
        {
        case PLAIN:
            predicted = static_cast<quint32>(mean);
            break;
        case LINE_1:
            predicted = past(index, 1);
            break;
        case LINE_2:
            predicted = 2 * past(index, 1) - past(index, 2);
            break;
        case LINE_3:
            predicted = 3 * (past(index, 1) - past(index, 2)) + past(index, 3);
            break;
        default:
            break;
        }
        samples[index] = static_cast<qint32>(read + predicted);
    }
    this->bits.CheckEnd();
    if(this->hasMeans)
    {
        const qint64 count = static_cast<qint64>(this->blockSize);
        const qint64 sum = std::accumulate(samples.begin() + static_cast<ptrdiff_t>(this->pastCount), samples.end(), this->version < 2 ? qint64{ 0 } : count / 2);
        const quint32 newMean = static_cast<quint32>(sum / count);
        std::shift_left(item.means.begin(), item.means.end(), 1);
        item.means.back() = static_cast<qint32>(this->version < 2 ? newMean : newMean << this->shift);
    }
    this->channel++;
    if(this->channel == this->channels.size())
    {
        this->channel = 0;
        Store();
    }
}

void NShortenDecoder::ReadPredicted(std::vector<qint32>& samples, qint32 mean, unsigned size)
{
    constexpr quint32 ROUNDING = 1 << FACTOR_BITS;
    const quint32 order = ReadNumber(ORDER_BITS);
    if(order > this->maxOrder)
    {
        ThrowDamaged();
    }
    std::vector<quint32> factors(order);
    for(quint32& factor : factors)
    {
        factor = static_cast<quint32>(ReadSigned(FACTOR_BITS));
    }
    const auto change = [&samples](size_t index, quint32 added)
    {
        samples[index] = static_cast<qint32>(static_cast<quint32>(samples[index]) + added);
    };
    const quint32 added = static_cast<quint32>(mean);
    for(size_t index = this->pastCount - order; index < this->pastCount; index++)
    {
        change(index, 0U - added);
    }
    for(size_t index = this->pastCount; index < samples.size(); index++)
    {
        quint32 sum = this->version < 2 ? 0 : ROUNDING;
        for(quint32 place = 0; place < order; place++)
        {
            sum += factors[place] * static_cast<quint32>(samples[index - place - 1]);
        }
        const quint32 predicted = static_cast<quint32>(static_cast<qint32>(sum) >> FACTOR_BITS);
        samples[index] = static_cast<qint32>(static_cast<quint32>(ReadSigned(size)) + predicted);
    }
    for(size_t index = this->pastCount; index < samples.size(); index++)
    {
        change(index, added);
    }
}

void NShortenDecoder::Store()
{
    const size_t start = this->buffer.size();
    this->buffer.resize(start + this->blockSize * this->channels.size() * this->sampleSize);
    quint8* out = this->buffer.data() + start;
    for(size_t index = this->pastCount; index < this->pastCount + this->blockSize; index++)
    {
        for(const NChannel& item : this->channels)
        {
            const quint32 sample = static_cast<quint32>(item.samples[index]) << this->shift;
            if(this->sampleSize == 1)
            {
                *out++ = static_cast<quint8>(sample);
            }
            else
            {
                *out++ = static_cast<quint8>(this->isBigEndian ? sample >> 8 : sample);
                *out++ = static_cast<quint8>(this->isBigEndian ? sample : sample >> 8);
            }
        }
    }
    for(NChannel& item : this->channels)
    {
        // The next block starts with the last samples of this one.
        std::copy(item.samples.end() - static_cast<ptrdiff_t>(this->pastCount), item.samples.end(), item.samples.begin());
    }
}

}
