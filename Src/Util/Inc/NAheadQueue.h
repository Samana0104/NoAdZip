#pragma once

#include "NSpareThreads.h"

namespace NoAdZip
{

// Work whose results are needed one after another. While the owner uses one result, other threads already prepare the next ones,
// if the processor has nothing else to do. The owner does the work that nobody has begun.
template <typename TResult>
class NAheadQueue final
{
public:
    // Runs on any thread. Exceptions come out of TakeFirst.
    using NWork = std::function<TResult()>;

    // maxCount: how much work can wait at the same time. With 0, the owner does all of it.
    explicit NAheadQueue(size_t maxCount)
        : maxCount(maxCount)
    {
    }
    // Waits for the other threads.
    ~NAheadQueue()
    {
        for(const NTaskPtr& task : this->tasks)
        {
            if(task->isTaken.test_and_set())
            {
                task->isDone.wait(false);
            }
        }
    }
    NAheadQueue(const NAheadQueue&) = delete;
    NAheadQueue& operator=(const NAheadQueue&) = delete;

    [[nodiscard]] bool IsEmpty() const
    {
        return this->tasks.empty();
    }
    // True if more work would keep other threads busy, or if there is none at all.
    [[nodiscard]] bool HasRoom() const
    {
        return this->tasks.empty() || (this->tasks.size() < this->maxCount && this->tasks.back()->isStarted);
    }
    void Add(NWork work)
    {
        this->tasks.push_back(std::make_shared<NTask>());
        this->tasks.back()->work = std::move(work);
        StartWaiting();
    }
    // Returns the oldest result. The queue must not be empty.
    [[nodiscard]] TResult TakeFirst()
    {
        const NTaskPtr task = std::move(this->tasks.front());
        this->tasks.pop_front();
        this->startedCount -= this->startedCount > 0 ? 1 : 0;
        StartWaiting(); // before this thread works or waits
        if(!task->isTaken.test_and_set())
        {
            task->Run();
        }
        else
        {
            task->isDone.wait(false);
        }
        if(task->error)
        {
            std::rethrow_exception(task->error);
        }
        return std::move(*task->result);
    }

private:
    struct NTask
    {
        void Run()
        {
            try
            {
                this->result.emplace(this->work());
            }
            catch(...)
            {
                this->error = std::current_exception();
            }
            this->work = nullptr;
            this->isDone.test_and_set();
            this->isDone.notify_all();
        }

        NWork work;
        bool isStarted = false;   // a helper has it, but may not have begun
        std::atomic_flag isTaken; // set by the thread that does the work
        std::atomic_flag isDone;
        std::optional<TResult> result;
        std::exception_ptr error;
    };
    using NTaskPtr = std::shared_ptr<NTask>;

    // Tasks for which there was no thread the last time
    void StartWaiting()
    {
        while(this->startedCount < std::min(this->tasks.size(), this->maxCount))
        {
            const NTaskPtr& task = this->tasks[this->startedCount];
            task->isStarted = NSpareThreads::TryStart([task]
                                                      {
                                                          if(!task->isTaken.test_and_set())
                                                          {
                                                              task->Run();
                                                          }
                                                      });
            if(!task->isStarted)
            {
                return;
            }
            this->startedCount++;
        }
    }

    size_t maxCount;
    std::deque<NTaskPtr> tasks;
    size_t startedCount = 0; // the tasks at the front that have a helper
};

}
