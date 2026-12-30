#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Turns around the bytes of each word of 16 or 32 bits, for formats that keep a stream of bits in such words.
class NWordSwapSource final : public NByteSource
{
public:
    // wordSize: 2 or 4 bytes
    explicit NWordSwapSource(NSourcePtr source, size_t wordSize = sizeof(quint32));

    // A short word at the end is filled up with zeros.
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t BUFFER_WORDS = 8 * 1024;

    NSourcePtr source;
    size_t wordSize = 0;
    std::vector<quint32> words;
    size_t readPos = 0;
    size_t endPos = 0;
};

}
