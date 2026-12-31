#include "NPcmSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 SIGN = 0x80;

[[nodiscard]] qint16 ExpandMu(quint8 stored)
{
    constexpr int BIAS = 0x84;
    const quint8 value = static_cast<quint8>(~stored);
    const int size = (((value & 0x0F) << 3) + BIAS) << (value >> 4 & 0x07);
    const int sample = (value & SIGN) != 0 ? BIAS - size : size - BIAS;
    return static_cast<qint16>(sample);
}

[[nodiscard]] qint16 ExpandA(quint8 stored)
{
    constexpr quint8 FLIPPED = 0x55;
    const quint8 value = stored ^ FLIPPED;
    const int exponent = value >> 4 & 0x07;
    const int start = ((value & 0x0F) << 4) + (exponent == 0 ? 0x008 : 0x108);
    const int size = exponent > 1 ? start << (exponent - 1) : start;
    const int sample = (value & SIGN) != 0 ? size : -size;
    return static_cast<qint16>(sample);
}

}

bool NPcmSource::NLayout::IsUsual() const
{
    return !this->hasOtherSign && this->law == NLaw::NONE && (!this->isBigEndian || this->sampleSize == 1);
}

NPcmSource::NPcmSource(NSourcePtr source, const NLayout& layout)
    : source(std::move(source))
    , layout(layout)
{
}

size_t NPcmSource::Read(quint8* out, size_t size)
{
    if(this->position == this->buffer.size())
    {
        Fill();
    }
    const size_t count = std::min(size, this->buffer.size() - this->position);
    std::copy_n(this->buffer.begin() + static_cast<ptrdiff_t>(this->position), count, out);
    this->position += count;
    return count;
}

void NPcmSource::Fill()
{
    constexpr size_t SAMPLE_COUNT = 16 * 1024;
    const size_t sampleSize = this->layout.sampleSize;
    this->position = 0;
    this->buffer.resize(SAMPLE_COUNT * sampleSize);
    size_t filled = 0;
    size_t count = 0;
    do
    {
        count = this->source->Read(this->buffer.data() + filled, this->buffer.size() - filled);
        filled += count;
    } while(count > 0 && filled % sampleSize != 0);
    this->buffer.resize(filled / sampleSize * sampleSize);
    if(this->layout.law != NLaw::NONE)
    {
        std::vector<quint8> expanded;
        expanded.reserve(this->buffer.size() * sizeof(qint16));
        for(const quint8 stored : this->buffer)
        {
            const quint16 sample = static_cast<quint16>(this->layout.law == NLaw::MU ? ExpandMu(stored) : ExpandA(stored));
            expanded.push_back(static_cast<quint8>(sample));
            expanded.push_back(static_cast<quint8>(sample >> 8));
        }
        this->buffer = std::move(expanded);
        return;
    }
    for(size_t start = 0; start < this->buffer.size(); start += sampleSize)
    {
        const std::span<quint8> sample = std::span(this->buffer).subspan(start, sampleSize);
        if(this->layout.isBigEndian)
        {
            std::ranges::reverse(sample);
        }
        if(this->layout.hasOtherSign)
        {
            sample.back() ^= SIGN;
        }
    }
}

}
