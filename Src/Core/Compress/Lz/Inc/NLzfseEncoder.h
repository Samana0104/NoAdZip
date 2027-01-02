#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// The LZFSE format of Apple
class NLzfseEncoder final : public NBlockEncoder
{
public:
    explicit NLzfseEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NPackLevel level;
};

}
