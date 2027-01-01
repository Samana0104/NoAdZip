#include "NChunkPacker.h"

namespace NoAdZip
{

void NChunkPacker::Run(NByteSource& source, size_t chunkSize, const NPackMonitor* monitor, const NPack& pack, const NUse& use)
{
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    Add(source, chunkSize, monitor, pack, use, pool);
    pool.Finish();
}

void NChunkPacker::Add(NByteSource& source, size_t chunkSize, const NPackMonitor* monitor, const NPack& pack, const NUse& use, NOrderedPool& pool)
{
    constexpr size_t PART_SIZE = 256 * 1024; // one thread takes many small chunks
    struct NPart
    {
        std::vector<quint8> data;
        std::vector<std::vector<quint8>> packed;
    };
    const size_t partSize = std::max<size_t>(1, PART_SIZE / chunkSize) * chunkSize;
    bool isAtEnd = false;
    while(!isAtEnd)
    {
        const auto part = std::make_shared<NPart>();
        part->data.resize(partSize);
        const size_t size = source.ReadFully(part->data.data(), partSize);
        part->data.resize(size);
        isAtEnd = size < partSize;
        const auto getChunk = [part, chunkSize](size_t start)
        {
            return std::span<const quint8>(part->data).subspan(start, std::min(chunkSize, part->data.size() - start));
        };
        pool.Add([part, getChunk, chunkSize, monitor, pack, use]
                 {
                     for(size_t start = 0; start < part->data.size(); start += chunkSize)
                     {
                         const std::span<const quint8> chunk = getChunk(start);
                         std::vector<quint8> packed = pack(chunk);
                         if(packed.size() >= chunk.size())
                         {
                             packed.clear();
                         }
                         part->packed.push_back(std::move(packed));
                         if(monitor)
                         {
                             monitor->Advance(chunk.size());
                         }
                     }
                     return [part, getChunk, chunkSize, use]
                     {
                         for(size_t index = 0; index < part->packed.size(); index++)
                         {
                             use(getChunk(index * chunkSize), part->packed[index]);
                         }
                     };
                 });
    }
}

}
