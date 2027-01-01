#pragma once

#include "NMatchFinder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Cuts data into literals and matches. Before it takes a match, it looks whether one byte later there is a better one.
class NLazyParser final
{
public:
    NLazyParser() = delete;

    static constexpr quint32 MIN_MATCH = 3;

    // start: where the new data begins. Matches can reach back before it.
    // useLiteral(position) and useMatch(match) get everything in order.
    template <typename TUseLiteral, typename TUseMatch>
        requires std::invocable<TUseLiteral, size_t> && std::invocable<TUseMatch, const NMatch&>
    static void Parse(std::span<const quint8> data, size_t start, quint32 windowSize, quint32 maxMatch, NPackLevel level, const TUseLiteral& useLiteral, const TUseMatch& useMatch)
    {
        const bool isFast = level == NPackLevel::FAST;
        const NChainFinder::NSettings settings{ windowSize, isFast ? 6U : 48U, isFast ? 32U : 160U, maxMatch, true };
        NChainFinder finder(data, settings);
        size_t pos = start;
        while(pos < data.size())
        {
            NMatch match = finder.Find(pos, MIN_MATCH - 1);
            while(match.length > 0 && match.length < settings.niceLength && pos + 1 < data.size())
            {
                const NMatch next = finder.Find(pos + 1, isFast ? match.length : match.length - 1);
                if(next.length == 0 || !IsBetter(next, match))
                {
                    break;
                }
                useLiteral(pos);
                pos++;
                match = next;
            }
            if(match.length == 0)
            {
                useLiteral(pos);
                pos++;
            }
            else
            {
                useMatch(match);
                pos += match.length;
            }
        }
    }

private:
    // Accepts a match one byte later only if it saves enough. Far matches cost more bits.
    [[nodiscard]] static inline bool IsBetter(const NMatch& next, const NMatch& match)
    {
        const int gain = 4 * (static_cast<int>(next.length) - static_cast<int>(match.length)) + static_cast<int>(std::bit_width(match.distance)) - static_cast<int>(std::bit_width(next.distance));
        return gain > 2;
    }
};

}
