#pragma once

#include "NFileReader.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

// Where a packed stream is in the archive file
struct NPackedRange
{
    quint64 offset = 0;
    quint64 size = 0;
};

// Opens packed streams in the archive file. Many programs pack large files in blocks that do not depend on each other.
// Those blocks are unpacked on several threads. Other streams are unpacked from start to end.
class NStreamSplitter final
{
public:
    NStreamSplitter() = delete;

    [[nodiscard]] static NSourcePtr Open(NPackerKind kind, const NFileReaderPtr& file, const NPackedRange& range);
    // LZMA2 data without a header
    [[nodiscard]] static NSourcePtr OpenLzma2(const NFileReaderPtr& file, const NPackedRange& range, quint32 dictionarySize);
};

}
