#pragma once

#include <QByteArray>

#include "NBlockCipher.h"

namespace NoAdZip
{

// LEA, a Korean standard (KS X 3246) that EGG archives can use. Keys of 128 or 256 bits
class NLea final : public NBlockCipher
{
public:
    explicit NLea(const QByteArray& key);

    void Encrypt(std::span<NBlock> blocks) const override;

private:
    static constexpr size_t MAX_ROUNDS = 32;

    std::vector<std::array<quint32, 6>> roundKeys;
};

}
