#pragma once

#include "NByteSource.h"
#include "NX86Filter.h"

namespace NoAdZip
{

// Turns the addresses in x86 code into absolute ones, because that packs better. NBranchDecoder turns them back.
class NX86Encoder final : public NByteSource
{
public:
    explicit NX86Encoder(NSourcePtr source);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    NX86Filter<true> filter;
    std::vector<quint8> buffer;
    size_t readPos = 0;
    size_t convertedEnd = 0;
    size_t dataEnd = 0;
};

}
