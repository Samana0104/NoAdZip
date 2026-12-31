#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The methods that only MPQ packs have. Each block stands on its own.
class NStormBlock final
{
public:
    using NBlock = std::vector<quint8>;

    NStormBlock() = delete;

    // All of these throw DAMAGED if there are more than maxSize bytes.

    // Implode of the "Data Compression Library" by PKWARE. The method of zip with the same name is different.
    [[nodiscard]] static NBlock Explode(std::span<const quint8> packed, size_t maxSize);
    // Huffman codes that change with the data
    [[nodiscard]] static NBlock UnpackHuffman(std::span<const quint8> packed, size_t maxSize);
    // Sound with 16 bits, stored as differences. This loses quality, so the original data cannot come back.
    [[nodiscard]] static NBlock UnpackSound(std::span<const quint8> packed, size_t channelCount, size_t maxSize);
    // Runs of zeros
    [[nodiscard]] static NBlock UnpackSparse(std::span<const quint8> packed, size_t maxSize);
};

}
