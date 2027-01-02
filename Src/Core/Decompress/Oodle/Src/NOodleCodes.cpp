#include "NOodleCodes.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned SYMBOL_COUNT = 256;

}

unsigned NOodleCodes::ReadGapCount(NBits& bits, unsigned symbolCount)
{
    if(symbolCount == SYMBOL_COUNT)
    {
        return 0;
    }
    const unsigned limit = std::min(SYMBOL_COUNT + 1 - symbolCount, symbolCount) * 2;
    const unsigned width = static_cast<unsigned>(std::bit_width(limit - 1));
    const unsigned shortCount = (1U << width) - limit; // numbers with one bit less
    unsigned count = bits.Read(width - 1);
    if(count >= shortCount)
    {
        count = (count << 1 | bits.Read(1)) - shortCount;
    }
    return count;
}

std::vector<NOodleCodes::NRun> NOodleCodes::ReadRuns(NBits& bits, unsigned symbolCount, std::span<const quint8> gaps)
{
    constexpr unsigned MAX_GAP_BITS = 8;
    constexpr unsigned MAX_RUN_BITS = 8;
    const auto readNumber = [&bits, &gaps](unsigned extra, unsigned maxBits)
    {
        const unsigned count = gaps.front() + extra;
        gaps = gaps.subspan(1);
        if(count > maxBits)
        {
            ThrowDamaged();
        }
        const unsigned number = (1U << count) + bits.Read(count);
        return number;
    };
    unsigned symbol = 0;
    unsigned left = symbolCount;
    if(gaps.size() % 2 != 0)
    {
        symbol = readNumber(1, MAX_GAP_BITS) - 1;
    }
    std::vector<NRun> runs;
    while(!gaps.empty())
    {
        NRun run;
        run.first = symbol;
        run.count = readNumber(0, MAX_RUN_BITS);
        if(run.count >= left)
        {
            ThrowDamaged();
        }
        left -= run.count;
        symbol += run.count + readNumber(1, MAX_GAP_BITS) - 1;
        runs.push_back(run);
    }
    if(symbol + left > SYMBOL_COUNT)
    {
        ThrowDamaged();
    }
    runs.push_back({ symbol, left });
    return runs;
}

}
