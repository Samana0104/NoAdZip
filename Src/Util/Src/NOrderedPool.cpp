#include "NOrderedPool.h"

namespace NoAdZip
{

NOrderedPool::NOrderedPool(size_t threadCount)
    : maxWaiting(threadCount + threadCount / 2 + 1)
{
    this->pool.setMaxThreadCount(static_cast<int>(threadCount));
}

NOrderedPool::~NOrderedPool()
{
    this->pool.clear();
    this->pool.waitForDone();
}

void NOrderedPool::Add(NWork work)
{
    const auto task = std::make_shared<std::packaged_task<NStep()>>(std::move(work));
    this->steps.push_back(task->get_future());
    this->pool.start([task]
                     {
                         (*task)();
                     });
    while(this->steps.size() > this->maxWaiting)
    {
        RunFirst();
    }
}

void NOrderedPool::AddStep(NStep step)
{
    std::promise<NStep> promise;
    promise.set_value(std::move(step));
    this->steps.push_back(promise.get_future());
}

void NOrderedPool::Finish()
{
    while(!this->steps.empty())
    {
        RunFirst();
    }
}

NBufferPool& NOrderedPool::GetBuffers()
{
    return this->buffers;
}

void NOrderedPool::RunFirst()
{
    std::future<NStep> first = std::move(this->steps.front());
    this->steps.pop_front();
    const NStep step = first.get();
    if(step)
    {
        step();
    }
}

}
