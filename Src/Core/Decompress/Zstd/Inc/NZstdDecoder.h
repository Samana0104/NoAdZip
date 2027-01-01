#pragma once

#include "NAheadQueue.h"
#include "NInputBuffer.h"
#include "NWindowDecoder.h"
#include "NXxHash.h"
#include "NZstdBlock.h"

namespace NoAdZip
{

// Zstandard frames (RFC 8878), without dictionaries. Joined frames are supported.
// Other threads help with the blocks, if there are any free.
class NZstdDecoder final : public NWindowDecoder
{
public:
    static constexpr quint32 MAGIC = 0xFD2FB528;

    // hasHelpers: false if other threads are already busy with other parts of the same file
    explicit NZstdDecoder(NInputPtr input, bool hasHelpers = true);

protected:
    void Decode() override;

private:
    // Runs on the thread of the reader, in the order of the data.
    using NStep = std::function<void()>;

    // These read the input, ahead of the steps that write the data.
    void ReadNext();
    // Returns false after the last frame.
    [[nodiscard]] bool ReadFrameHeader();
    void AddBlock();
    void AddStep(NStep step);

    NInputPtr input;
    bool isInputEnd = false;
    bool isInFrame = false;
    bool isFirstFrame = true;
    bool hasChecksum = false;
    size_t maxBlockSize = 0;
    NZstdBlock::NTables tables;

    // For the steps
    NXxHash64 contentHash;
    NZstdBlock::NOffsets repeatOffsets{};
    std::vector<std::shared_ptr<NZstdBlock>> freeBlocks; // to use their memory again

    NAheadQueue<NStep> steps; // the last member, so that other threads stop before the rest is gone
};

}
