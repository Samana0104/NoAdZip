#pragma once

#include "NByteSource.h"
#include "NX86Filter.h"

namespace NoAdZip
{

// Executable code is stored with absolute addresses, because that packs better. One kind for each processor
enum class NBranchKind
{
    X86,
    ARM,
    ARM_THUMB,
    ARM64,
    POWERPC,
    SPARC,
    IA64,
    RISCV
};

// Turns the addresses in executable code back into relative ones (the BCJ filters of 7z and xz).
class NBranchDecoder final : public NByteSource
{
public:
    NBranchDecoder(NSourcePtr source, NBranchKind kind, quint32 startOffset = 0);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Converts as much of the data as possible and returns its size. The rest needs the bytes that follow.
    size_t Convert(quint8* data, size_t size);

    NSourcePtr source;
    NBranchKind kind;
    quint32 position = 0; // of the start of the buffer, in the whole data
    std::vector<quint8> buffer;
    size_t readPos = 0;
    size_t convertedEnd = 0;
    size_t dataEnd = 0;
    NX86Filter<false> x86;
};

}
