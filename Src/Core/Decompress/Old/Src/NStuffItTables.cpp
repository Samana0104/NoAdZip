#include "NStuffItTables.h"

#include <QFile>
#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SET_COUNT = 5;

struct NData
{
    QByteArray bytes;
    std::array<NStuffItTables::NCodeSet, SET_COUNT> sets;
    std::array<quint16, NStuffItTables::RANDOM_COUNT> gaps{};
};

const NData& GetData()
{
    static const NData DATA = []
    {
        NData data;
        QFile file(QStringLiteral(":/Res/Data/stuffit.bin"));
        if(!file.open(QIODevice::ReadOnly))
        {
            throw NArchiveError(NArchiveErrorKind::READ_FAILED);
        }
        data.bytes = file.readAll();
        std::span<const quint8> rest(reinterpret_cast<const quint8*>(data.bytes.constData()), static_cast<size_t>(data.bytes.size()));
        const auto take = [&rest](const size_t size)
        {
            const std::span<const quint8> part = rest.first(size);
            rest = rest.subspan(size);
            return part;
        };
        for(NStuffItTables::NCodeSet& set : data.sets)
        {
            const size_t offsetCount = take(1).front();
            set.afterBytes = take(NStuffItTables::SYMBOLS);
            set.afterMatches = take(NStuffItTables::SYMBOLS);
            set.offsets = take(offsetCount);
        }
        for(quint16& gap : data.gaps)
        {
            gap = qFromBigEndian<quint16>(take(sizeof(quint16)).data());
        }
        return data;
    }();
    return DATA;
}

}

NStuffItTables::NCodeSet NStuffItTables::GetCodeSet(const size_t number)
{
    if(number < 1 || number > SET_COUNT)
    {
        ThrowDamaged();
    }
    return GetData().sets[number - 1];
}

const std::array<quint16, NStuffItTables::RANDOM_COUNT>& NStuffItTables::GetRandomGaps()
{
    return GetData().gaps;
}

}
