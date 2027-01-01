#include "NWavpackBitFilter.h"

namespace NoAdZip
{

std::array<qint32, 256> NWavpackBitChances::Make(quint8 startRate)
{
    constexpr qint32 START = 0x808000;
    constexpr qint32 DOWN = 0x00010000;
    constexpr qint32 WHOLE = 0x100FFFF;
    std::array<qint32, 256> chances{};
    qint32 value = START;
    int rate = startRate << 8;
    const auto lower = [&value](int count)
    {
        for(; count > 0; count--)
        {
            value += (DOWN - value) >> 8;
        }
    };
    lower((rate + 128) >> 8);
    for(size_t index = 0; index < chances.size() / 2; index++)
    {
        chances[index] = value;
        chances[chances.size() - 1 - index] = WHOLE - value;
        if(value > DOWN)
        {
            constexpr int MAX_RATE = 1 << 20; // the value does not change any more
            rate = std::min(rate + ((rate * RATE_STEP + 128) >> 8), MAX_RATE);
            lower((rate + 64) >> 7);
        }
    }
    return chances;
}

}
