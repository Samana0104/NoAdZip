#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// Formats that pack one stream of data and know nothing about files
enum class NPackerKind
{
    NONE,
    GZIP,
    BZIP2,
    XZ,
    LZMA,
    LZIP,
    ZSTD,
    LZ4,
    LZOP,
    COMPRESS,
    LZFSE,
    SNAPPY,
    PBZ,   // chunks of Apple with several methods
    BROTLI // has no magic number, so Detect does not find it
};

class NStreamPacker final
{
public:
    // Enough bytes for Detect
    static constexpr size_t MAGIC_SIZE = 1024;

    NStreamPacker() = delete;

    // Recognizes packed data by its first bytes.
    [[nodiscard]] static NPackerKind Detect(const QByteArray& head);
    // Returns a source of the unpacked data.
    [[nodiscard]] static NSourcePtr Open(NPackerKind kind, NSourcePtr source);
};

}
