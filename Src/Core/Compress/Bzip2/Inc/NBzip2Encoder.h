#pragma once

#include "NBlockEncoder.h"
#include "NMsbBitWriter.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// BZip2. The blocks are independent, but they do not start at whole bytes.
class NBzip2Encoder final : public NBlockEncoder
{
public:
    explicit NBzip2Encoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    void Begin(NByteSink& sink) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    size_t sizeDigit; // blocks have this many times 100000 bytes
    NMsbBitWriter writer;
    quint32 streamCrc = 0;
};

}
