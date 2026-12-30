#include "NAheadSource.h"

#include "NArchiveError.h"
#include "NSpareThreads.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BUFFER_SIZE = 256 * 1024;
constexpr quint64 MIN_SIZE = 1024 * 1024; // smaller data is not worth another thread
constexpr std::chrono::milliseconds MAX_START_TIME(5);

}

NSourcePtr NAheadSource::Wrap(NSourcePtr source, std::optional<quint64> size)
{
    if(!source->IsReady() && size.value_or(MIN_SIZE) >= MIN_SIZE)
    {
        source = std::make_unique<NAheadSource>(std::move(source));
    }
    return source;
}

NAheadSource::NAheadSource(NSourcePtr source)
    : state(std::make_shared<NState>())
{
    this->state->source = std::move(source);
}

NAheadSource::~NAheadSource()
{
    std::unique_lock lock(this->state->mutex);
    this->state->isStopping = true;
    this->state->changed.notify_all();
    if(this->isStarted && !this->isDirect)
    {
        this->state->changed.wait(lock, [this]
                                  {
                                      return this->state->isDone;
                                  });
    }
    // The other thread can still hold the state for a moment. The source must not outlive this object, because it keeps the file open.
    const NSourcePtr source = std::move(this->state->source);
    lock.unlock();
}

bool NAheadSource::IsReady() const
{
    return true;
}

void NAheadSource::NState::Run()
{
    std::unique_lock lock(this->mutex);
    if(this->isTaken || this->isStopping)
    {
        return; // too late
    }
    this->isTaken = true;
    this->changed.notify_all();
    bool isAtEnd = false;
    while(!isAtEnd)
    {
        this->changed.wait(lock, [this]
                           {
                               return this->isStopping || this->filledCount - this->usedCount < BUFFER_COUNT;
                           });
        if(this->isStopping)
        {
            break;
        }
        NBuffer& buffer = this->buffers[this->filledCount % BUFFER_COUNT];
        lock.unlock();
        std::exception_ptr newError;
        size_t size = 0;
        buffer.size = 0;
        try
        {
            size = Fill(buffer);
        }
        catch(...)
        {
            newError = std::current_exception();
        }
        lock.lock();
        this->error = newError;
        isAtEnd = newError || size < BUFFER_SIZE;
        this->filledCount += buffer.size > 0 ? 1 : 0; // also the data before an error
        this->isDone = isAtEnd;
        this->changed.notify_all();
    }
    this->isDone = true;
    this->changed.notify_all();
}

size_t NAheadSource::NState::Fill(NBuffer& buffer)
{
    if(!buffer.data)
    {
        buffer.data = std::make_unique_for_overwrite<quint8[]>(BUFFER_SIZE);
    }
    while(buffer.size < BUFFER_SIZE)
    {
        const size_t count = this->source->Read(buffer.data.get() + buffer.size, BUFFER_SIZE - buffer.size);
        if(count == 0)
        {
            break;
        }
        buffer.size += count;
    }
    return buffer.size;
}

void NAheadSource::Start()
{
    this->isStarted = true;
    this->isDirect = !NSpareThreads::TryStart([shared = this->state]
                                              {
                                                  shared->Run();
                                              });
    if(!this->isDirect)
    {
        // The other thread may be busy with something else for long. Then this one does the work.
        std::unique_lock lock(this->state->mutex);
        const bool isTaken = this->state->changed.wait_for(lock, MAX_START_TIME, [this]
                                                           {
                                                               return this->state->isTaken;
                                                           });
        this->state->isTaken = true;
        this->isDirect = !isTaken;
    }
}

bool NAheadSource::Prepare()
{
    NState& shared = *this->state;
    if(this->hasCurrent && this->position < shared.buffers[shared.usedCount % BUFFER_COUNT].size)
    {
        return true;
    }
    std::unique_lock lock(shared.mutex);
    if(this->hasCurrent)
    {
        this->hasCurrent = false;
        shared.usedCount++;
        shared.changed.notify_all();
    }
    shared.changed.wait(lock, [&shared]
                        {
                            return shared.isDone || shared.filledCount > shared.usedCount;
                        });
    this->position = 0;
    this->hasCurrent = shared.filledCount > shared.usedCount;
    if(!this->hasCurrent && shared.error)
    {
        std::rethrow_exception(shared.error);
    }
    return this->hasCurrent;
}

size_t NAheadSource::Read(quint8* out, size_t size)
{
    if(!this->isStarted)
    {
        Start();
    }
    size_t count = 0;
    if(this->isDirect)
    {
        count = this->state->source->Read(out, size);
    }
    else if(size > 0 && Prepare())
    {
        const NBuffer& buffer = this->state->buffers[this->state->usedCount % BUFFER_COUNT];
        count = std::min(size, buffer.size - this->position);
        std::memcpy(out, buffer.data.get() + this->position, count);
        this->position += count;
    }
    return count;
}

void NAheadSource::Skip(quint64 size)
{
    if(!this->isStarted)
    {
        Start();
    }
    if(this->isDirect)
    {
        this->state->source->Skip(size);
        return;
    }
    while(size > 0)
    {
        if(!Prepare())
        {
            ThrowDamaged();
        }
        const NBuffer& buffer = this->state->buffers[this->state->usedCount % BUFFER_COUNT];
        const quint64 count = std::min<quint64>(size, buffer.size - this->position);
        this->position += static_cast<size_t>(count);
        size -= count;
    }
}

}
