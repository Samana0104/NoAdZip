#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// How Inno Setup stores the addresses of calls and jumps in x86 code
enum class NCallKind
{
    STREAM,      // every call
    BLOCK,       // near calls, in blocks of 64 KiB
    SIGNED_BLOCK // the same, but the highest byte of calls to the front is flipped
};

// Turns the addresses in x86 code back into relative ones (the filter of Inno Setup).
class NCallDecoder final : public NByteSource
{
public:
    NCallDecoder(NByteSource& source, NCallKind kind);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t BLOCK_SIZE = 64 * 1024;

    void ConvertStream(std::span<quint8> data);
    void ConvertBlock(std::span<quint8> data) const;

    NByteSource& source;
    NCallKind kind;
    std::vector<quint8> buffer;
    size_t readPos = 0;
    size_t dataEnd = 0;
    quint32 position = 0; // of the start of the buffer, in the whole data
    quint32 address = 0;  // what is left of an address that goes on in the next buffer
    int addressLeft = 0;
};

}
