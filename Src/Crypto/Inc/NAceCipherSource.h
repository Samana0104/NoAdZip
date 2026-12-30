#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// Decrypts data in ACE archives: Blowfish as a chain of blocks, with a key from SHA-0.
class NAceCipherSource final : public NByteSource
{
public:
    NAceCipherSource(NSourcePtr source, const QByteArray& password);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t BLOCK_WORDS = 2;
    static constexpr size_t BLOCK_SIZE = BLOCK_WORDS * sizeof(quint32);
    static constexpr size_t BUFFER_SIZE = 64 * 1024;
    using NBlock = std::array<quint32, BLOCK_WORDS>;

    void MakeKeys(const QByteArray& password);
    [[nodiscard]] quint32 Mix(quint32 value) const;
    void Encrypt(NBlock& block) const;
    void Decrypt(NBlock& block) const;
    void Refill();

    NSourcePtr source;
    std::array<quint32, 18> keys{};
    std::array<std::array<quint32, 256>, 4> boxes{};
    NBlock previous{};
    std::vector<quint8> buffer;
    size_t readPos = 0;
    size_t endPos = 0;
};

}
