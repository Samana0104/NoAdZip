#pragma once

#include <QtTypes>

namespace NoAdZip
{

// An old cipher that works on blocks of 8 bytes. The first byte of a block is the highest one of the number.
class NSmallCipher
{
public:
    static constexpr size_t BLOCK_SIZE = 8;

    NSmallCipher() = default;
    virtual ~NSmallCipher() = default;
    NSmallCipher(const NSmallCipher&) = default;
    NSmallCipher& operator=(const NSmallCipher&) = default;

    [[nodiscard]] virtual quint64 Encrypt(quint64 block) const = 0;
};

}
