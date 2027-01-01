#pragma once

#include "NBlockEncoder.h"
#include "NLzmaPacker.h"

namespace NoAdZip
{

// The .lzma format, from before .xz. It is a single stream that cannot be cut, so all of the data stays in memory.
class NLzmaFileEncoder final : public NBlockEncoder
{
public:
    explicit NLzmaFileEncoder(NPackLevel level);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;
    void Finish(NByteSink& sink) override;

private:
    static constexpr size_t MAX_SIZE = 1024 * 1024 * 1024;

    NLzmaPacker::NSettings settings;
    std::vector<quint8> all;
};

}
