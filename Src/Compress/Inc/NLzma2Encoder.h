#pragma once

#include "NBlockEncoder.h"
#include "NLzmaPacker.h"

namespace NoAdZip
{

// LZMA2 without a container, as in 7z. Each block starts with a new dictionary.
class NLzma2Encoder final : public NBlockEncoder
{
public:
    explicit NLzma2Encoder(NPackLevel level);

    // The byte that tells decoders how large the dictionary is
    [[nodiscard]] static quint8 GetDictionaryProperty(quint32 dictionarySize);
    [[nodiscard]] quint8 GetDictionaryProperty() const;

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] quint64 GetBlockMemory() const override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NLzmaPacker::NSettings settings;
};

}
