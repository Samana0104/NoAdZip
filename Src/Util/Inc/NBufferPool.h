#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Gives out large buffers and uses them again. New memory from the system is slow, because it is cleared page by page.
// Safe to use from several threads.
class NBufferPool final
{
public:
    using NBuffer = std::shared_ptr<quint8[]>;

    NBufferPool();
    NBufferPool(const NBufferPool&) = delete;
    NBufferPool& operator=(const NBufferPool&) = delete;

    // The content is not set. The buffer comes back on its own, and may live longer than the pool.
    [[nodiscard]] NBuffer Take(size_t size);

private:
    struct NFreeBuffer
    {
        std::unique_ptr<quint8[]> bytes;
        size_t size = 0;
    };

    struct NState
    {
        std::mutex mutex;
        std::vector<NFreeBuffer> buffers;
    };

    std::shared_ptr<NState> state;
};

}
