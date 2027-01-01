#pragma once

#include "NBlockCipher.h"

namespace NoAdZip
{

// Mixes data with encrypted counters (CTR). Doing this twice gives the original data.
class NCounterStream final
{
public:
    enum class NCounterKind
    {
        LITTLE_ENDIAN_FROM_ONE, // AES of WinZip
        BIG_ENDIAN_FROM_ZERO    // LEA of EGG
    };

    NCounterStream(std::unique_ptr<NBlockCipher> cipher, NCounterKind kind);

    void Apply(quint8* data, size_t size);

private:
    static constexpr size_t BLOCKS_AT_ONCE = 256;
    static constexpr size_t KEY_BYTES = BLOCKS_AT_ONCE * NBlockCipher::BLOCK_SIZE;

    void MakeKeyStream();

    std::unique_ptr<NBlockCipher> cipher;
    NCounterKind kind;
    quint64 counter;
    std::vector<NBlockCipher::NBlock> keyStream;
    size_t keyPos = KEY_BYTES; // bytes used
};

}
