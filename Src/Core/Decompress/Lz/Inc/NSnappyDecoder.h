#pragma once

#include "NInputBuffer.h"

namespace NoAdZip
{

// Files of Snappy (.sz), which consist of packed blocks with up to 64 KB
class NSnappyDecoder final : public NByteSource
{
public:
    static constexpr QByteArrayView MAGIC{ "\xFF\x06\x00\x00sNaPpY", 10 };

    explicit NSnappyDecoder(NInputPtr input);

    // Unpacks one block, which starts with its size. Throws DAMAGED if there are more than maxSize bytes.
    [[nodiscard]] static std::vector<quint8> UnpackBlock(std::span<const quint8> packed, size_t maxSize);
    // How the checksums are stored
    [[nodiscard]] static quint32 MaskCrc(quint32 crc);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NInputPtr input;
    std::vector<quint8> data;
    size_t readPos = 0;
};

}
