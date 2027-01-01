#pragma once

#include <QByteArray>

namespace NoAdZip
{

// CRC-32C, which newer file systems use (reflected polynomial 0x82F63B78).
class NCrc32c final
{
public:
    NCrc32c() = delete;

    // Start with crc = 0 and pass the result back in for the next piece of data.
    [[nodiscard]] static quint32 Update(quint32 crc, const quint8* data, size_t size);
    [[nodiscard]] static quint32 Get(const QByteArray& data);
};

}
