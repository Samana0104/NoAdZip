#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Data that is stored in packed blocks of the same size. Blocks are unpacked when they are needed, and the last ones are kept,
// so that formats can read any part of the unpacked data.
class NBlockImage final
{
public:
    using NBlock = std::vector<quint8>;
    // Returns the unpacked block. Called on several threads. May return less than the block size only for the last block.
    using NLoad = std::function<NBlock(quint64 index)>;

    // Throws TOO_LARGE if the blocks are too large to be kept in memory.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& container, quint64 size, quint64 blockSize, NLoad load);

    NBlockImage(quint64 size, quint64 blockSize, NLoad load);
    NBlockImage(const NBlockImage&) = delete;
    NBlockImage& operator=(const NBlockImage&) = delete;

private:
    using NBlockPtr = std::shared_ptr<const NBlock>;

    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t size);
    [[nodiscard]] NBlockPtr GetBlock(quint64 index);

    quint64 size;
    quint64 blockSize;
    NLoad load;
    std::mutex keptMutex;
    std::deque<std::pair<quint64, NBlockPtr>> kept;
};

}
