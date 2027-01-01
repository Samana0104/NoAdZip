#pragma once

#include <QtTypes>

namespace NoAdZip
{

enum class NBlockMethod
{
    STORED,
    ZLIB,
    DEFLATE,  // without the header of zlib
    LZ4,      // may have other bytes behind it
    LZO,      // LZO1X
    LZO_RUNS, // LZO1X with a code for zeros, from the Linux kernel
    ZSTD,
    ZSTD_BARE,  // without the magic number
    LZMA_MICRO, // LZMA with the properties in the first byte
    LZJB,
    ZERO_RUNS // ZLE of ZFS
};

// Unpacks the blocks of file systems, which know the unpacked size from somewhere else.
class NBlockUnpacker final
{
public:
    using NBlock = std::vector<quint8>;

    NBlockUnpacker() = delete;

    // Returns up to maxSize bytes, and ignores the rest.
    [[nodiscard]] static NBlock Unpack(NBlockMethod method, std::span<const quint8> packed, size_t maxSize);
    // Throws DAMAGED if the result is not that long.
    [[nodiscard]] static NBlock UnpackAll(NBlockMethod method, std::span<const quint8> packed, size_t size);
};

}
