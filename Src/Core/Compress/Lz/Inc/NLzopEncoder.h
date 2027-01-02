#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Files of lzop (.lzo)
class NLzopEncoder final : public NBlockEncoder
{
public:
    explicit NLzopEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    void Begin(NByteSink& sink) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NPackLevel level;
};

}
