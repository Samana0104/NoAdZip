#include "NCrc32c.h"

#include "NCrcEngine.h"

namespace NoAdZip
{

quint32 NCrc32c::Update(quint32 crc, const quint8* data, size_t size)
{
    constexpr quint32 POLYNOMIAL = 0x82F63B78;
    const quint32 result = NCrcEngine<POLYNOMIAL>::Update(crc, data, size);
    return result;
}

quint32 NCrc32c::Get(const QByteArray& data)
{
    const quint32 crc = Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    return crc;
}

}
