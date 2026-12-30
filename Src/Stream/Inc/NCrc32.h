#pragma once

#include <QtTypes>

namespace NoAdZip
{

// CRC-32 as used by zip, gzip, 7z, and others (reflected polynomial 0xEDB88320).
class NCrc32 final
{
public:
    NCrc32() = delete;

    // Start with crc = 0 and pass the result back in for the next piece of data.
    [[nodiscard]] static quint32 Update(quint32 crc, const quint8* data, size_t size);
};

}
