#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Files of Snappy (.sz)
class NSnappyEncoder final : public NBlockEncoder
{
public:
    explicit NSnappyEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    void Begin(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NPackLevel level;
};

}
