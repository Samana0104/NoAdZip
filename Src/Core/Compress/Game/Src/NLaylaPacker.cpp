#include "NLaylaPacker.h"

#include <QtEndian>

#include "NLaylaBlock.h"
#include "NMatchFinder.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

using NBlock = NLaylaBlock;

void WriteLength(NMsbBitWriter& out, quint32 length)
{
    size_t level = 0;
    for(quint32 left = length - static_cast<quint32>(NBlock::MIN_MATCH);;)
    {
        const unsigned bits = NBlock::LENGTH_BITS[level];
        const quint32 full = (1U << bits) - 1;
        const quint32 part = std::min(left, full);
        out.Write(part, bits);
        if(part != full)
        {
            return;
        }
        left -= full;
        level = std::min(level + 1, NBlock::LENGTH_BITS.size() - 1);
    }
}

}

std::vector<quint8> NLaylaPacker::Pack(std::span<const quint8> data, NPackLevel level)
{
    constexpr size_t MAX_SIZE = std::numeric_limits<qint32>::max();
    constexpr quint32 MAX_DISTANCE = (1U << NBlock::DISTANCE_BITS) - 1 + NBlock::MIN_MATCH;
    constexpr quint32 MAX_LENGTH = 64 * 1024;
    if(data.size() <= NBlock::PLAIN_SIZE || data.size() > MAX_SIZE)
    {
        return {};
    }
    // The decoder starts at the end of the file.
    const std::vector<quint8> turned(data.rbegin(), data.rend() - static_cast<ptrdiff_t>(NBlock::PLAIN_SIZE));
    NChainFinder finder(turned, { MAX_DISTANCE, level == NPackLevel::FAST ? 8U : level == NPackLevel::BEST ? 512U
                                                                                                           : 64U,
                                  256, MAX_LENGTH, true });
    const auto find = [&finder, &turned](size_t pos)
    {
        NMatch match = pos + NBlock::MIN_MATCH <= turned.size() ? finder.Find(pos, static_cast<quint32>(NBlock::MIN_MATCH) - 1) : NMatch{};
        if(match.length > 0 && match.distance < NBlock::MIN_MATCH)
        {
            // The data repeats, so it can also come from further back.
            match.distance *= 3;
            match.length = match.distance <= pos ? static_cast<quint32>(NMatchFinder::CountEqual(turned.data() + pos - match.distance, turned.data() + pos, std::min<size_t>(turned.size() - pos, MAX_LENGTH))) : 0;
        }
        match.length = match.length < NBlock::MIN_MATCH ? 0 : match.length;
        return match;
    };
    NMsbBitWriter out;
    NMatch match = find(0);
    for(size_t pos = 0; pos < turned.size();)
    {
        const NMatch next = match.length > 0 && pos + 1 < turned.size() ? find(pos + 1) : NMatch{};
        if(match.length == 0 || next.length > match.length + 1)
        {
            out.Write(turned[pos], 9); // a zero, and the byte
            pos++;
            match = next.length > 0 ? next : pos < turned.size() && match.length == 0 ? find(pos)
                                                                                      : NMatch{};
            continue;
        }
        out.Write(1, 1);
        out.Write(match.distance - static_cast<quint32>(NBlock::MIN_MATCH), NBlock::DISTANCE_BITS);
        WriteLength(out, match.length);
        pos += match.length;
        match = pos < turned.size() ? find(pos) : NMatch{};
    }
    out.Align();
    const std::vector<quint8> bits = out.TakeBytes();
    std::vector<quint8> packed(NBlock::HEADER_SIZE);
    std::ranges::copy(NBlock::MARK, packed.begin());
    qToLittleEndian(static_cast<quint32>(turned.size()), packed.data() + NBlock::MARK.size());
    qToLittleEndian(static_cast<quint32>(bits.size()), packed.data() + NBlock::MARK.size() + sizeof(quint32));
    packed.insert(packed.end(), bits.rbegin(), bits.rend());
    packed.insert(packed.end(), data.begin(), data.begin() + static_cast<ptrdiff_t>(NBlock::PLAIN_SIZE));
    if(packed.size() >= data.size())
    {
        packed.clear();
    }
    return packed;
}

}
