#pragma once

#include "NByteSource.h"
#include "NSmallCipher.h"

namespace NoAdZip
{

// Like NFeedbackSource (CFB), but for ciphers with blocks of 8 bytes
class NSmallFeedbackSource final : public NByteSource
{
public:
    NSmallFeedbackSource(NSourcePtr source, std::shared_ptr<const NSmallCipher> cipher, quint64 startBlock);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    std::shared_ptr<const NSmallCipher> cipher;
    std::array<quint8, NSmallCipher::BLOCK_SIZE> mask{};
    quint64 previous;
    size_t maskPos = NSmallCipher::BLOCK_SIZE;
};

}
