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

NBlockSource::NBlockSource(quint64 blockSize, NNext next)
    : next(std::move(next))
    , maxAhead(static_cast<size_t>(std::min<quint64>(MAX_AHEAD_MEMORY / std::max<quint64>(blockSize, 1), NSpareThreads::GetMaxCount())))
{
}

NBlockSource::NBlockSource(quint64 blockCount, quint64 blockSize, NLoad load)
    : NBlockSource(blockSize, CountBlocks(blockCount, std::move(load)))
{
}

NBlockSource::~NBlockSource()
{
    for(const NTaskPtr& task : this->ahead)
    {
        if(task->isTaken.test_and_set())
        {
            task->result.get_future().wait();
        }
    }
}

NBlockSource::NTaskPtr NBlockSource::MakeTask()
{
    NTaskPtr task;
    if(this->isAtEnd)
    {
        return task;
    }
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
        task = std::make_shared<NTask>();
        task->work = std::move(work);
    }
    return task;
}

void NBlockSource::StartAhead()
{
    // Tasks for which there was no thread the last time
    for(const NTaskPtr& task : this->ahead)
    {
        if(!task->isStarted)
        {
            task->isStarted = NSpareThreads::TryStart([task]
                                                      {
                                                          if(task->isTaken.test_and_set())
                                                          {
                                                              return;
                                                          }
                                                          try
                                                          {
                                                              task->result.set_value(task->work());
                                                          }
                                                          catch(...)
                                                          {
                                                              task->result.set_exception(std::current_exception());
                                                          }
                                                      });
        }
        if(!task->isStarted)
        {
            return;
        }
    }
}

size_t NBlockSource::Read(quint8* out, size_t size)
{
    while(this->position == this->block.size())
    {
        this->block.clear();
        this->position = 0;
        NTaskPtr task;
        if(!this->ahead.empty())
        {
            task = std::move(this->ahead.front());
            this->ahead.pop_front();
        }
        else
        {
            task = MakeTask();
        }
        if(!task)
        {
            return 0;
        }
        // Keep the other threads busy before this one works or waits.
        StartAhead();
        while(this->ahead.size() < this->maxAhead && (this->ahead.empty() || this->ahead.back()->isStarted))
        {
            NTaskPtr nextTask = MakeTask();
            if(!nextTask)
            {
                break;
            }
            this->ahead.push_back(std::move(nextTask));
            StartAhead();
        }
        const NStep step = task->isTaken.test_and_set() ? task->result.get_future().get() : task->work();
        this->block = step();
    }
    const size_t count = std::min(size, this->block.size() - this->position);
    std::memcpy(out, this->block.data() + this->position, count);
    this->position += count;
    return count;
}

}
