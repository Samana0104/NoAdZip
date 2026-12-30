#pragma once

#include "NLzxDecoder.h"

namespace NoAdZip
{

// Unpacks LZX data and restores the addresses of calls in x86 code.
class NLzxSource final : public NByteSource
{
public:
    NLzxSource(NInputPtr input, const NLzxStyle& style, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void ReadFrame();

    NLzxDecoder decoder;
    std::vector<quint8> frame; // the addresses are restored for one frame at a time
    size_t frameSize = 0;
    size_t readPos = 0;
    quint64 frameStart = 0;
};

}
