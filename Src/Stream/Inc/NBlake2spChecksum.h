#pragma once

#include "NChecksum.h"

namespace NoAdZip
{

// BLAKE2sp, which RAR 5 can use in place of CRC-32: eight BLAKE2s hashes that take turns, and one more over their results
class NBlake2spChecksum final : public NChecksum
{
public:
    static constexpr size_t HASH_SIZE = 32;

    explicit NBlake2spChecksum(QByteArray expected);

    void Update(const quint8* data, size_t size) override;
    [[nodiscard]] bool IsMatch() const override;
    // The hash of the data so far
    [[nodiscard]] QByteArray GetHash() const;

private:
    static constexpr size_t BLOCK_SIZE = 64;
    static constexpr size_t LEAF_COUNT = 8;

    // One BLAKE2s hash. The last block is kept back, because it is mixed in differently.
    class NNode final
    {
    public:
        NNode(quint32 index, quint32 depth, bool isLast);

        void Update(const quint8* data, size_t size);
        [[nodiscard]] std::array<quint8, HASH_SIZE> Finish();

    private:
        void Compress(const quint8* block, bool isFinal);

        std::array<quint32, 8> state;
        std::array<quint8, BLOCK_SIZE> pending{};
        size_t pendingSize = 0;
        quint64 totalSize = 0;
        bool isLast;
    };

    QByteArray expected;
    std::vector<NNode> leaves;
    quint64 position = 0;
};

}
