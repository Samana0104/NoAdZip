#pragma once

#include "NArchiveError.h"
#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// A part of a folder in one cabinet file
struct NCabSegment
{
    quint64 offset = 0; // of the first data block
    quint32 blockCount = 0;
    quint8 reservedSize = 0; // unused bytes in the header of each block
};

// A unit of packed data in a cabinet, which can hold many files. It can continue in the next cabinet.
struct NCabFolder
{
    quint16 method = 0; // the lowest 4 bits are the kind, the higher ones are settings
    quint64 size = 0;   // of the unpacked data
    std::vector<NCabSegment> segments;
    bool isIncomplete = false; // a cabinet of the set is missing

    static constexpr quint16 KIND_MASK = 0x0F;
    static constexpr quint16 KIND_QUANTUM = 2;

    // Builds the decoder.
    [[nodiscard]] static NSourcePtr Open(const NFileReaderPtr& file, const std::shared_ptr<const NCabFolder>& folder);
};

}
