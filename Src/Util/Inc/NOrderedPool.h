#pragma once

#include <QThreadPool>

#include "NBufferPool.h"

namespace NoAdZip
{

// Runs work on several threads, and hands over the results in the order in which the work was added.
class NOrderedPool final
{
public:
    // Runs on the thread that calls Add and Finish.
    using NStep = std::function<void()>;
    // Runs on a worker thread and returns the step that uses its result.
    using NWork = std::function<NStep()>;

    explicit NOrderedPool(size_t threadCount);
    // Drops the steps that were not run yet.
    ~NOrderedPool();
    NOrderedPool(const NOrderedPool&) = delete;
    NOrderedPool& operator=(const NOrderedPool&) = delete;

    // Runs earlier steps while too much work is waiting, so memory stays bounded.
    // Exceptions of the work and of the steps come out here or in Finish.
    void Add(NWork work);
    // Adds a step that runs after the steps of all earlier work.
    void AddStep(NStep step);
    // Runs all steps.
    void Finish();
    // For the data of the work. Blocks have much the same size, so their buffers are used again.
    [[nodiscard]] NBufferPool& GetBuffers();

private:
    void RunFirst();

    std::deque<std::future<NStep>> steps;
    size_t maxWaiting;
    NBufferPool buffers;
    QThreadPool pool; // the last member, so that its threads end before the others are destroyed
};

}
