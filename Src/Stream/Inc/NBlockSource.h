#pragma once

#include "NAheadQueue.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Data in blocks that can be unpacked without the blocks before them. While the reader uses one block,
// other threads already unpack the next ones, if the processor has nothing else to do.
class NBlockSource final : public NByteSource
{
public:
    using NBlock = std::vector<quint8>;
    // Returns the data. Runs on the thread of the reader, in the order of the blocks.
    using NStep = std::function<NBlock()>;
    // Unpacks a block on any thread.
    using NWork = std::function<NStep()>;
    // Returns the work for the next block, or an empty function at the end. Runs on the thread of the reader.
    using NNext = std::function<NWork()>;
    // Unpacks the block with this number on any thread.
    using NLoad = std::function<NBlock(quint64 index)>;

    // blockSize: the size of an unpacked block or more, which limits how many are kept in memory.
    // maxAhead: how many blocks other threads may prepare, if more threads would not make it faster.
    // All functions may throw NArchiveError. The reader gets it after the data of the blocks before.
    NBlockSource(quint64 blockSize, NNext next, size_t maxAhead = std::numeric_limits<size_t>::max());
    NBlockSource(quint64 blockCount, quint64 blockSize, NLoad load);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void AddNext();

    NNext next;
    bool isAtEnd = false; // next has no more blocks
    NBlock block;
    size_t position = 0; // in block
    NAheadQueue<NStep> ahead;
};

}
