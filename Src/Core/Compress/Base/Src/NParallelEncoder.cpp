#include "NParallelEncoder.h"

#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_TOTAL_MEMORY = 4ULL * 1024 * 1024 * 1024;

// A block with the data before it
struct NBlock
{
    NBufferPool::NBuffer buffer;
    size_t historySize = 0;
    size_t size = 0; // without the history

    [[nodiscard]] std::span<const quint8> GetAll() const
    {
        return { this->buffer.get(), this->historySize + this->size };
    }

    [[nodiscard]] std::span<const quint8> GetOriginal() const
    {
        return { this->buffer.get() + this->historySize, this->size };
    }
};

// The step holds the block too, because it can still use the data.
[[nodiscard]] NOrderedPool::NStep Encode(NBlockEncoder& encoder, NByteSink& sink, const NBlock& block, bool isLast)
{
    return [&encoder, block, step = encoder.Encode(block.GetAll(), block.historySize, isLast, sink)]
    {
        encoder.AddOriginal(block.GetOriginal());
        if(step)
        {
            step();
        }
    };
}

// Reads the blocks here, and only compresses them on the threads.
void AddRead(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink, NOrderedPool& pool)
{
    const size_t blockSize = encoder.GetBlockSize();
    const size_t maxHistory = encoder.GetHistorySize();
    // Reads the next block behind the end of the previous one.
    const auto readBlock = [&](const NBlock& previous)
    {
        NBlock block;
        block.historySize = std::min(maxHistory, previous.historySize + previous.size);
        block.buffer = pool.GetBuffers().Take(block.historySize + blockSize);
        if(block.historySize > 0)
        {
            const std::span<const quint8> history = previous.GetAll().last(block.historySize);
            std::copy(history.begin(), history.end(), block.buffer.get());
        }
        block.size = source.ReadFully(block.buffer.get() + block.historySize, blockSize);
        return block;
    };

    NBlock block = readBlock({});
    bool isLast = false;
    while(!isLast)
    {
        NBlock next;
        isLast = block.size < blockSize;
        if(!isLast)
        {
            next = readBlock(block);
            isLast = next.size == 0;
        }
        pool.Add([&encoder, &sink, block, isLast]
                 {
                     NOrderedPool::NStep step = Encode(encoder, sink, block, isLast);
                     return step;
                 });
        block = std::move(next);
    }
}

// The threads also read the data. Returns false if the source can not do that.
[[nodiscard]] bool AddTaken(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink, NOrderedPool& pool)
{
    // The end of a block is also read by the thread with the next one.
    struct NTakenBlock
    {
        NTakenPart start;
        NTakenPart end;
    };
    const size_t blockSize = encoder.GetBlockSize();
    const size_t maxHistory = encoder.GetHistorySize();
    if(maxHistory > blockSize / 2)
    {
        return false; // too much would be read twice
    }
    std::optional<NTakenPart> first = source.Take(blockSize - maxHistory);
    if(!first)
    {
        return false;
    }
    NTakenBlock block{ std::move(*first), {} };
    const auto takeEnd = [&source, maxHistory](NTakenBlock& taken)
    {
        if(maxHistory > 0)
        {
            taken.end = source.Take(maxHistory).value();
        }
    };
    takeEnd(block);
    NTakenPart history;
    bool isLast = false;
    while(!isLast)
    {
        NTakenBlock next;
        isLast = block.start.size + block.end.size < blockSize;
        if(!isLast)
        {
            next.start = source.Take(blockSize - maxHistory).value();
            takeEnd(next);
            isLast = next.start.size == 0;
        }
        pool.Add([&encoder, &sink, &buffers = pool.GetBuffers(), history, block, isLast]
                 {
                     NBlock data;
                     data.historySize = history.size;
                     data.size = block.start.size + block.end.size;
                     data.buffer = buffers.Take(data.historySize + data.size);
                     quint8* out = data.buffer.get();
                     for(const NTakenPart* const part : { &history, &block.start, &block.end })
                     {
                         if(part->size > 0)
                         {
                             part->read(out);
                             out += part->size;
                         }
                     }
                     NOrderedPool::NStep step = Encode(encoder, sink, data, isLast);
                     return step;
                 });
        history = std::move(block.end);
        block = std::move(next);
    }
    return true;
}

}

size_t NParallelEncoder::GetThreadCount(const NBlockEncoder& encoder)
{
    size_t count = std::max(1U, std::thread::hardware_concurrency());
    const quint64 blockMemory = encoder.GetBlockMemory();
    if(blockMemory > 0)
    {
        count = static_cast<size_t>(std::clamp<quint64>(MAX_TOTAL_MEMORY / blockMemory, 1, count));
    }
    return count;
}

void NParallelEncoder::Run(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink)
{
    NOrderedPool pool(GetThreadCount(encoder));
    Add(source, encoder, sink, pool);
    pool.Finish();
}

void NParallelEncoder::Add(NByteSource& source, NBlockEncoder& encoder, NByteSink& sink, NOrderedPool& pool)
{
    pool.AddStep([&encoder, &sink]
                 {
                     encoder.Begin(sink);
                 });
    if(!AddTaken(source, encoder, sink, pool))
    {
        AddRead(source, encoder, sink, pool);
    }
    pool.AddStep([&encoder, &sink]
                 {
                     encoder.Finish(sink);
                 });
}

std::vector<quint8> NParallelEncoder::Pack(std::span<const quint8> data, NBlockEncoder& encoder)
{
    NVectorSink sink;
    encoder.Begin(sink);
    size_t start = 0;
    do
    {
        const size_t history = std::min(start, encoder.GetHistorySize());
        const size_t size = std::min(encoder.GetBlockSize(), data.size() - start);
        encoder.AddOriginal(data.subspan(start, size));
        encoder.Encode(data.subspan(start - history, history + size), history, start + size == data.size(), sink)();
        start += size;
    } while(start < data.size());
    encoder.Finish(sink);
    return std::move(sink.GetBytes());
}

}
