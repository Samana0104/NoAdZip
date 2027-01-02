#include "NSpikeBlock.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

std::vector<quint8> NSpikeBlock::Unpack(std::span<const quint8> packed, size_t size)
{
    constexpr unsigned KIND_COUNT = 8; // in one byte, starting with the highest bit
    if(size / MAX_MATCH > packed.size())
    {
        ThrowDamaged();
    }
    std::vector<quint8> out;
    out.reserve(size);
    unsigned kinds = 0;
    unsigned kindsLeft = 0;
    for(size_t pos = 0; out.size() < size;)
    {
        const auto need = [&pos, &packed](size_t count)
        {
            if(count > packed.size() - pos)
            {
                ThrowDamaged();
            }
        };
        if(kindsLeft == 0)
        {
            need(1);
            kinds = packed[pos++];
            kindsLeft = KIND_COUNT;
        }
        kindsLeft--;
        if((kinds >> kindsLeft & 1) != 0)
        {
            need(1);
            out.push_back(packed[pos++]);
            continue;
        }
        need(sizeof(quint16));
        const quint16 pair = qFromLittleEndian<quint16>(packed.data() + pos);
        pos += sizeof(quint16);
        const size_t distance = WINDOW - (pair & (WINDOW - 1));
        const size_t length = (pair >> DISTANCE_BITS) + MIN_MATCH;
        if(distance > out.size() || length > size - out.size())
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < length; index++)
        {
            out.push_back(out[out.size() - distance]);
        }
    }
    return out;
}

}
