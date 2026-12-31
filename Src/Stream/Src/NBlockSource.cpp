#include "NBlockSource.h"

#include "NSpareThreads.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_AHEAD_MEMORY = 1024ULL * 1024 * 1024;

NBlockSource::NNext CountBlocks(quint64 blockCount, NBlockSource::NLoad load)
{
    const auto sharedLoad = std::make_shared<const NBlockSource::NLoad>(std::move(load));
    return [blockCount, sharedLoad, index = quint64{ 0 }]() mutable
    {
        NBlockSource::NWork work;
        if(index < blockCount)
        {
            work = [sharedLoad, current = index]
            {
                auto block = std::make_shared<NBlockSource::NBlock>((*sharedLoad)(current));
                return [block]
                {
                    return std::move(*block);
                };
            };
            index++;
        }
        return work;
    };
}

}

NBlockSource::NBlockSource(quint64 blockSize, NNext next, size_t maxAhead)
    : next(std::move(next))
    , ahead(static_cast<size_t>(std::min<quint64>({ MAX_AHEAD_MEMORY / std::max<quint64>(blockSize, 1), NSpareThreads::GetMaxCount(), maxAhead })) + 1)
{
}

NBlockSource::NBlockSource(quint64 blockCount, quint64 blockSize, NLoad load)
    : NBlockSource(blockSize, CountBlocks(blockCount, std::move(load)))
{
}

void NBlockSource::AddNext()
{
    NWork work;
    try
    {
        work = this->next();
        this->isAtEnd = !work;
    }
    catch(...)
    {
        this->isAtEnd = true;
        work = [error = std::current_exception()]() -> NStep
        {
            std::rethrow_exception(error);
        };
    }
    if(work)
    {
        this->ahead.Add(std::move(work));
    }
}

size_t NBlockSource::Read(quint8* out, size_t size)
{
    while(this->position == this->block.size())
    {
        this->block.clear();
        this->position = 0;
        while(!this->isAtEnd && this->ahead.HasRoom())
        {
            AddNext();
        }
        if(this->ahead.IsEmpty())
        {
            return 0;
        }
        const NStep step = this->ahead.TakeFirst();
        this->block = step();
    }
    const size_t count = std::min(size, this->block.size() - this->position);
    std::memcpy(out, this->block.data() + this->position, count);
    this->position += count;
    return count;
}

}
