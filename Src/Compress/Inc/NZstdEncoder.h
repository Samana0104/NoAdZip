#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Zstandard (RFC 8878). Each block is a frame of its own, so that decoders can also use several threads.
class NZstdEncoder final : public NBlockEncoder
{
public:
    explicit NZstdEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] quint64 GetBlockMemory() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NPackLevel level;
};

}
