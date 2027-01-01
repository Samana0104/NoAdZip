#include "NMpegBands.h"

#include "NMpegHead.h"
#include "NMpegTables.h"

namespace NoAdZip
{

const NMpegBands& NMpegBands::Get(size_t table, bool isShort, bool isMixed)
{
    static const std::array<std::array<NMpegBands, 3>, NMpegTables::RATE_COUNT> LISTS = []
    {
        std::array<std::array<NMpegBands, 3>, NMpegTables::RATE_COUNT> lists;
        constexpr size_t MIXED_START = 3; // of the short bands. The long ones before it cover the same numbers.
        for(size_t rate = 0; rate < lists.size(); rate++)
        {
            for(size_t kind = 0; kind < lists[rate].size(); kind++)
            {
                NMpegBands& list = lists[rate][kind];
                const size_t firstShort = kind == 1 ? 0 : MIXED_START;
                size_t limit = NMpegHead::GRANULE_SIZE;
                if(kind > 0)
                {
                    const auto& sizes = NMpegTables::SHORT_SIZES[rate];
                    limit = WINDOW_COUNT * std::accumulate(sizes.begin(), sizes.begin() + static_cast<ptrdiff_t>(firstShort), size_t{ 0 });
                }
                size_t start = 0;
                for(size_t band = 0; start < limit; band++)
                {
                    list.bands.push_back({ start, NMpegTables::LONG_SIZES[rate][band] });
                    start += NMpegTables::LONG_SIZES[rate][band];
                }
                list.longCount = list.bands.size();
                for(size_t band = firstShort; kind > 0 && band < NMpegTables::SHORT_BANDS; band++)
                {
                    for(quint8 window = 0; window < WINDOW_COUNT; window++)
                    {
                        list.bands.push_back({ start, NMpegTables::SHORT_SIZES[rate][band], window });
                        start += NMpegTables::SHORT_SIZES[rate][band];
                    }
                }
            }
        }
        return lists;
    }();
    return LISTS[table][!isShort ? 0 : isMixed ? 2
                                               : 1];
}

}
