#include "NBufferPool.h"

namespace NoAdZip
{

NBufferPool::NBufferPool()
    : state(std::make_shared<NState>())
{
}

NBufferPool::NBuffer NBufferPool::Take(size_t size)
{
    NFreeBuffer found;
    {
        const std::scoped_lock lock(this->state->mutex);
        std::vector<NFreeBuffer>& buffers = this->state->buffers;
        const auto fitting = std::find_if(buffers.begin(), buffers.end(), [size](const NFreeBuffer& buffer)
                                          {
                                              return buffer.size >= size;
                                          });
        // One that is too small is dropped, so that the pool does not grow.
        const auto taken = fitting != buffers.end() ? fitting : buffers.begin();
        if(taken != buffers.end())
        {
            found = std::move(*taken);
            *taken = std::move(buffers.back());
            buffers.pop_back();
        }
    }
    if(found.size < size)
    {
        found.bytes.reset();
        found = { std::make_unique_for_overwrite<quint8[]>(size), size };
    }
    const size_t bufferSize = found.size;
    return NBuffer(found.bytes.release(), [state = this->state, bufferSize](quint8* bytes)
                   {
                       std::unique_ptr<quint8[]> owned(bytes);
                       const std::scoped_lock lock(state->mutex);
                       state->buffers.push_back({ std::move(owned), bufferSize });
                   });
}

}
