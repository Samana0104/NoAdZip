#pragma once

#include "NByteSource.h"
#include "NOrderedPool.h"
#include "NPackMonitor.h"

namespace NoAdZip
{

// Cuts data into chunks of the same size and packs each of them on its own, on several threads.
// This is how images are packed whose chunks can be read in any order.
class NChunkPacker final
{
public:
    // Runs on several threads. Returns no bytes if the chunk does not get smaller.
    using NPack = std::function<std::vector<quint8>(std::span<const quint8> chunk)>;
    // Runs in the order of the chunks. packed: the result of NPack
    using NUse = std::function<void(std::span<const quint8> chunk, std::vector<quint8>& packed)>;

    NChunkPacker() = delete;

    // The last chunk can be smaller. monitor may be nullptr.
    static void Run(NByteSource& source, size_t chunkSize, const NPackMonitor* monitor, const NPack& pack, const NUse& use);
    // The same with a pool that is also used for other work
    static void Add(NByteSource& source, size_t chunkSize, const NPackMonitor* monitor, const NPack& pack, const NUse& use, NOrderedPool& pool);
};

}
