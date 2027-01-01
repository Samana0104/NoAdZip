#include "NCrc32.h"

#include "NCrcEngine.h"

namespace NoAdZip
{

quint32 NCrc32::Update(quint32 crc, const quint8* data, size_t size)
{
    constexpr quint32 POLYNOMIAL = 0xEDB88320;
    const quint32 result = NCrcEngine<POLYNOMIAL>::Update(crc, data, size);
    return result;
}

}
