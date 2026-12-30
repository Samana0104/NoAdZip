#pragma once

#include "NByteSource.h"
#include "NChecksum.h"

namespace NoAdZip
{

// Passes data through and checks it when all of it was read.
class NChecksumSource final : public NByteSource
{
public:
    // size: how much data there is
    NChecksumSource(NSourcePtr source, quint64 size, std::unique_ptr<NChecksum> checksum);

    // Throws CHECKSUM together with the last bytes.
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    quint64 leftSize;
    std::unique_ptr<NChecksum> checksum;
};

}
