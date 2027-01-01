#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"
#include "NXxHash.h"

namespace NoAdZip
{

// LZ4 frames with blocks that do not depend on each other
class NLz4Encoder final : public NBlockEncoder
{
public:
    explicit NLz4Encoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    void Begin(NByteSink& sink) override;
    void AddOriginal(std::span<const quint8> data) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

    // Only the data of one block, without a frame around it
    [[nodiscard]] static std::vector<quint8> PackBlock(std::span<const quint8> data, NPackLevel level);

private:
    NPackLevel level;
    NXxHash32 contentHash;
};

}
