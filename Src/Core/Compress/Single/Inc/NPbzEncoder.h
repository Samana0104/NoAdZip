#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// The chunks of Apple around packed data, with LZFSE or LZMA
class NPbzEncoder final : public NBlockEncoder
{
public:
    enum class NMethod
    {
        LZFSE,
        LZMA
    };

    NPbzEncoder(NMethod method, NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] quint64 GetBlockMemory() const override;
    void Begin(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NMethod method;
    NPackLevel level;
};

}
