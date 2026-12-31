#include "NSampleSource.h"

namespace NoAdZip
{

NSampleSource::NSampleSource(const NSoundFormat& format)
    : format(format)
{
}

size_t NSampleSource::Read(quint8* out, size_t size)
{
    if(this->position == this->bytes.size())
    {
        this->samples.clear();
        this->bytes.clear();
        this->position = 0;
        ReadSamples(this->samples);
        Store(this->samples, this->format, this->bytes);
    }
    const size_t count = std::min(size, this->bytes.size() - this->position);
    std::copy_n(this->bytes.begin() + static_cast<ptrdiff_t>(this->position), count, out);
    this->position += count;
    return count;
}

void NSampleSource::Store(std::span<const qint32> samples, const NSoundFormat& format, std::vector<quint8>& out)
{
    constexpr quint32 UNSIGNED_ZERO = 0x80; // samples of one byte have no sign
    const size_t sampleSize = format.GetSampleSize();
    const unsigned shift = static_cast<unsigned>(sampleSize) * 8 - format.bits;
    const quint32 added = sampleSize == 1 && !format.isDsd ? UNSIGNED_ZERO : 0;
    const size_t start = out.size();
    out.resize(start + samples.size() * sampleSize);
    quint8* pos = out.data() + start;
    for(const qint32 sample : samples)
    {
        quint32 value = (static_cast<quint32>(sample) << shift) + added;
        for(size_t index = 0; index < sampleSize; index++)
        {
            *pos++ = static_cast<quint8>(value);
            value >>= 8;
        }
    }
}

}
