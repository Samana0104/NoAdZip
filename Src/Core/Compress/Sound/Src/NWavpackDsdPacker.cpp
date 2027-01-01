#include "NWavpackDsdPacker.h"

#include "NWavpackBitFilter.h"

namespace NoAdZip
{

namespace
{

// Splits a range by how likely each bit is. Any number inside of the last range stands for all bits.
class NRange final
{
public:
    explicit NRange(QByteArray& out)
        : out(out)
    {
    }

    void Write(bool isOne, qint32 chance)
    {
        const quint32 split = ((this->high - this->low) >> 8) * static_cast<quint32>(chance >> 16);
        if(isOne)
        {
            this->high = this->low + split;
        }
        else
        {
            this->low += split + 1;
        }
        constexpr quint32 TOP = 0xFF000000;
        while(((this->low ^ this->high) & TOP) == 0)
        {
            this->out.append(static_cast<char>(this->high >> 24));
            this->high = this->high << 8 | 0xFF;
            this->low <<= 8;
        }
    }

    void Finish()
    {
        for(int shift = 24; shift >= 0; shift -= 8)
        {
            this->out.append(static_cast<char>(this->low >> shift));
        }
    }

private:
    QByteArray& out;
    quint32 low = 0;
    quint32 high = ~0U;
};

}

QByteArray NWavpackDsdPacker::Pack(std::span<const qint32> samples, size_t channelCount, quint8 speed)
{
    constexpr char SINGLE_BITS = 3; // the way of packing
    constexpr quint8 START_RATE = 15;
    constexpr std::array<quint8, 5> START{ 128, 128, 128, 128, 128 };
    QByteArray packed;
    packed.append(static_cast<char>(speed));
    packed.append(SINGLE_BITS);
    packed.append(static_cast<char>(START_RATE));
    packed.append(static_cast<char>(NWavpackBitChances::RATE_STEP));
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        packed.append(reinterpret_cast<const char*>(START.data()), static_cast<qsizetype>(START.size()));
        packed.append(2, '\0'); // the factor
    }
    std::array<qint32, 256> chances = NWavpackBitChances::Make(START_RATE);
    std::vector<NWavpackBitFilter> filters(channelCount, NWavpackBitFilter(START));
    NRange range(packed);
    for(size_t index = 0; index < samples.size(); index += channelCount)
    {
        for(int bit = 7; bit >= 0; bit--)
        {
            for(size_t channel = 0; channel < channelCount; channel++)
            {
                const bool isOne = (samples[index + channel] >> bit & 1) != 0;
                qint32& chance = chances[filters[channel].GetIndex()];
                range.Write(isOne, chance);
                NWavpackBitChances::Update(chance, isOne);
                filters[channel].Add(isOne);
            }
        }
        for(NWavpackBitFilter& filter : filters)
        {
            static_cast<void>(filter.TakeByte());
        }
    }
    range.Finish();
    return packed;
}

}
