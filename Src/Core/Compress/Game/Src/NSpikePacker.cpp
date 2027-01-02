#include "NSpikePacker.h"

#include "NMatchFinder.h"
#include "NSpikeBlock.h"

namespace NoAdZip
{

std::vector<quint8> NSpikePacker::Pack(std::span<const quint8> data, NPackLevel level)
{
    using NBlock = NSpikeBlock;
    constexpr unsigned KIND_COUNT = 8;
    NChainFinder finder(data, { NBlock::WINDOW, level == NPackLevel::FAST ? 8U : 256U, NBlock::MAX_MATCH, NBlock::MAX_MATCH, true });
    std::vector<quint8> packed;
    size_t kindsPos = 0;
    unsigned kindsLeft = 0;
    const auto addKind = [&packed, &kindsPos, &kindsLeft](bool isPlain)
    {
        if(kindsLeft == 0)
        {
            kindsPos = packed.size();
            packed.push_back(0);
            kindsLeft = KIND_COUNT;
        }
        kindsLeft--;
        packed[kindsPos] = static_cast<quint8>(packed[kindsPos] | (isPlain ? 1 : 0) << kindsLeft);
    };
    NMatch match = data.empty() ? NMatch{} : finder.Find(0, NBlock::MIN_MATCH);
    for(size_t pos = 0; pos < data.size();)
    {
        const size_t length = match.length;
        const NMatch next = pos + 1 < data.size() ? finder.Find(pos + 1, NBlock::MIN_MATCH) : NMatch{};
        if(length == 0 || next.length > length)
        {
            addKind(true);
            packed.push_back(data[pos]);
            pos++;
            match = next;
            continue;
        }
        addKind(false);
        const quint32 pair = static_cast<quint32>((length - NBlock::MIN_MATCH) << NBlock::DISTANCE_BITS | (NBlock::WINDOW - match.distance));
        packed.push_back(static_cast<quint8>(pair));
        packed.push_back(static_cast<quint8>(pair >> 8));
        pos += length;
        match = pos < data.size() ? finder.Find(pos, NBlock::MIN_MATCH) : NMatch{};
    }
    return packed;
}

}
