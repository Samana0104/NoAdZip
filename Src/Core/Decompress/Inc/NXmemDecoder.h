#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// LZX data in the form of the Xbox (XMemCompress), where each frame has its size in front of it
class NXmemDecoder final : public NByteSource
{
public:
    // size: of the unpacked data
    NXmemDecoder(NSourcePtr packed, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr frames;
};

}
