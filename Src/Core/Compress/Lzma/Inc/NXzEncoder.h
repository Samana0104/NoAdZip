#pragma once

#include "NBlockEncoder.h"
#include "NLzmaPacker.h"

namespace NoAdZip
{

// The .xz format with LZMA2. The sizes are in the block headers, so that decoders can also use several threads.
class NXzEncoder final : public NBlockEncoder
{
public:
    // hasChecksum: false inside zip files, which have a checksum of their own. Some programs cannot read both.
    // maxDictionarySize: file systems have little memory for reading.
    explicit NXzEncoder(NPackLevel level, bool hasChecksum = true, quint32 maxDictionarySize = std::numeric_limits<quint32>::max());

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] quint64 GetBlockMemory() const override;
    void Begin(NByteSink& sink) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    struct NRecord
    {
        quint64 packedSize; // with the header and the checksum, without padding
        quint64 size;
    };

    NLzmaPacker::NSettings settings;
    std::array<quint8, 2> streamFlags;
    std::vector<NRecord> records;
};

}
