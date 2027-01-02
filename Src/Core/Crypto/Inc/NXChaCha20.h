#pragma once

#include <QByteArray>

namespace NoAdZip
{

// XChaCha20, a stream cipher. Doing this twice gives the original data.
class NXChaCha20 final
{
public:
    static constexpr qsizetype KEY_SIZE = 32;
    static constexpr qsizetype NONCE_SIZE = 24;

    // Throws DAMAGED if the sizes are wrong.
    NXChaCha20(const QByteArray& key, const QByteArray& nonce);

    // Changes the bytes in place. Each call goes on where the last one stopped.
    void Apply(std::span<quint8> data);

private:
    static constexpr size_t WORD_COUNT = 16;
    static constexpr size_t BLOCK_SIZE = WORD_COUNT * sizeof(quint32);
    static constexpr size_t LANE_COUNT = 8; // blocks that are made at once
    using NWords = std::array<quint32, WORD_COUNT>;
    using NLanes = std::array<std::array<quint32, LANE_COUNT>, WORD_COUNT>;

    static void Mix(NLanes& lanes);
    void MakeKeyStream();

    NWords state{};
    std::array<quint8, BLOCK_SIZE * LANE_COUNT> keyStream{};
    size_t keyPos = BLOCK_SIZE * LANE_COUNT; // bytes used
};

}
