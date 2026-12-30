#pragma once

#include <QtTypes>

namespace NoAdZip
{

// CRC-64 as used by xz (reflected ECMA-182 polynomial).
class NCrc64 final
{
public:
    NCrc64() = delete;

    // Start with crc = 0 and pass the result back in for the next piece of data.
    [[nodiscard]] static quint64 Update(quint64 crc, const quint8* data, size_t size);
};

}
