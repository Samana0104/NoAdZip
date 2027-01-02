#pragma once

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Brotli (RFC 7932). It does not use the words that the format knows, so very small texts can get a little larger than with other programs.
class NBrotliEncoder final : public NBlockEncoder
{
public:
    explicit NBrotliEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    [[nodiscard]] quint64 GetBlockMemory() const override;
    void Begin(NByteSink& sink) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

    // Packs a small file as a whole.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);

private:
    NPackLevel level;
};

}
