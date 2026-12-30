#pragma once

#include "NByteSource.h"
#include "NChecksum.h"

namespace NoAdZip
{

// The data of one entry: a part of a longer stream, checked against the size and CRC-32 in the archive.
class NEntrySource final : public NByteSource
{
public:
    // Without a size, the entry ends where the source ends.
    NEntrySource(NByteSource& source, std::optional<quint64> size, std::optional<quint32> crc);

    // Throws DAMAGED if the source ends too early, CHECKSUM if the CRC-32 is wrong at the end.
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    // Another checksum besides the CRC-32
    void SetChecksum(std::unique_ptr<NChecksum> newChecksum);
    // Moves the source to the end of the entry, without checking the CRC-32.
    void SkipRest();

private:
    NByteSource& source;
    std::optional<quint64> leftSize;
    std::optional<quint32> expectedCrc;
    quint32 crc = 0;
    std::unique_ptr<NChecksum> checksum;
    bool isFinished = false;
};

}
