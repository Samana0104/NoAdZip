#include "NParallelEncoder.h"

#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_TOTAL_MEMORY = 4ULL * 1024 * 1024 * 1024;

using NBlockData = std::shared_ptr<std::vector<quint8>>;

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
    const size_t blockSize = encoder.GetBlockSize();
    const size_t maxHistory = encoder.GetHistorySize();
    // Reads the next block behind the end of the previous one.
    const auto readBlock = [&](const NBlockData& previous)
    {
        const size_t historySize = previous ? std::min(maxHistory, previous->size()) : 0;
        auto data = std::make_shared<std::vector<quint8>>(historySize + blockSize);
        if(historySize > 0)
        {
            std::copy(previous->end() - static_cast<ptrdiff_t>(historySize), previous->end(), data->begin());
        }
        const size_t count = source.ReadFully(data->data() + historySize, blockSize);
        data->resize(historySize + count);
        if(data->size() * 2 < data->capacity())
        {
            data->shrink_to_fit();
        }
        return std::pair(std::move(data), historySize);
    };

    pool.AddStep([&encoder, &sink]
                 {
                     encoder.Begin(sink);
                 });
    auto [data, historySize] = readBlock(nullptr);
    bool isLast = false;
    while(!isLast)
    {
        NBlockData nextData;
        size_t nextHistory = 0;
        isLast = data->size() - historySize < blockSize;
        if(!isLast)
        {
            std::tie(nextData, nextHistory) = readBlock(data);
            isLast = nextData->size() == nextHistory;
        }
        pool.AddStep([&encoder, data, historySize]
                     {
                         encoder.AddOriginal(std::span(*data).subspan(historySize));
                     });
        pool.Add([&encoder, &sink, data, historySize, isLast]
                 {
                     // The step holds the data too, because it can still use it.
                     return [data, step = encoder.Encode(*data, historySize, isLast, sink)]
                     {
                         if(step)
                         {
                             step();
                         }
                     };
                 });
        data = std::move(nextData);
        historySize = nextHistory;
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
