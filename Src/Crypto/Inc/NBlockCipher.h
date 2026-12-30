#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A cipher that works on blocks of 16 bytes
class NBlockCipher
{
public:
    static constexpr size_t BLOCK_SIZE = 16;
    using NBlock = std::array<quint8, BLOCK_SIZE>;

    NBlockCipher() = default;
    virtual ~NBlockCipher() = default;
    NBlockCipher(const NBlockCipher&) = delete;
    NBlockCipher& operator=(const NBlockCipher&) = delete;

    virtual void Encrypt(std::span<NBlock> blocks) const = 0;
};

}
