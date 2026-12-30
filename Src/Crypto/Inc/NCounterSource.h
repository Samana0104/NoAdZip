#pragma once

#include "NByteSource.h"
#include "NCounterStream.h"

namespace NoAdZip
{

// Decrypts data that was mixed with encrypted counters (CTR).
class NCounterSource final : public NByteSource
{
public:
    NCounterSource(NSourcePtr source, std::unique_ptr<NBlockCipher> cipher, NCounterStream::NCounterKind kind);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    NCounterStream stream;
};

}
