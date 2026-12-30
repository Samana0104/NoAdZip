#pragma once

#include "NBlockEncoder.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Compresses a stream on several threads.
class NParallelEncoder final
{
public:
    NParallelEncoder() = delete;

    // The number of threads for an encoder, limited by the memory it needs
    [[nodiscard]] static size_t GetThreadCount(const NBlockEncoder& encoder);

    // Writes everything, including the header and the trailer.
    static void Run(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink);
    // The same with a pool that is also used for other work. encoder and sink have to live until the pool is finished.
    static void Add(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink, NOrderedPool& pool);
};

}
