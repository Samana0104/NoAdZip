#pragma once

#include "NDeflateEncoder.h"

namespace NoAdZip
{

// Deflate with the header and the checksum of zlib (RFC 1950)
class NZlibEncoder final : public NBlockEncoder
{
public:
    explicit NZlibEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    void Begin(NByteSink& sink) override;
    void AddOriginal(std::span<const quint8> data) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

    // Compresses in one go, on this thread.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);
    // Start with sum = 1.
    [[nodiscard]] static quint32 UpdateAdler(quint32 sum, std::span<const quint8> data);

private:
    NDeflateEncoder deflate;
    quint32 sum = 1;
};

}
