#include "NPartSource.h"

#include "NSpareThreads.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BUFFER_SIZE = 256 * 1024;
constexpr quint64 MAX_AHEAD_MEMORY = 1024ULL * 1024 * 1024;

}

NPartSource::NPartSource(quint64 partCount, quint64 partSize, NOpen open)
    : partCount(partCount)
    , maxAhead(static_cast<size_t>(std::min<quint64>(MAX_AHEAD_MEMORY / std::max<quint64>(partSize, 1), NSpareThreads::GetMaxCount())) + 1)
    , state(std::make_shared<NState>())
{
    this->state->open = std::move(open);
}

NPartSource::~NPartSource()
{
    this->source.reset();
    std::unique_lock lock(this->state->mutex);
    this->state->isStopping = true;
    for(const std::shared_ptr<NPart>& part : this->parts)
    {
        if(part->isTaken)
        {
            this->state->changed.wait(lock, [&part]
                                      {
                                          return part->isDone;
                                      });
        }
        part->isTaken = true;
    }
    // A thread that starts too late can still hold the state for a moment, but the archive file must not stay open.
    const NOpen open = std::move(this->state->open);
    lock.unlock();
}

bool NPartSource::IsReady() const
{
    return true;
}

void NPartSource::NState::Unpack(NPart& part)
{
    std::unique_lock lock(this->mutex);
    if(part.isTaken)
    {
        return; // too late
    }
    part.isTaken = true;
    NSourcePtr source;
    std::exception_ptr error;
    bool isAtEnd = false;
    while(!isAtEnd && !this->isStopping)
    {
        NBuffer buffer;
        if(!this->freeBuffers.empty())
        {
            buffer = std::move(this->freeBuffers.back());
            this->freeBuffers.pop_back();
        }
        lock.unlock();
        buffer.size = 0;
        try
        {
            if(!source)
            {
                source = this->open(part.index);
            }
            if(!buffer.data)
            {
                buffer.data = std::make_unique_for_overwrite<quint8[]>(BUFFER_SIZE);
            }
            while(!isAtEnd && buffer.size < BUFFER_SIZE)
            {
                const size_t count = source->Read(buffer.data.get() + buffer.size, BUFFER_SIZE - buffer.size);
                buffer.size += count;
                isAtEnd = count == 0;
            }
        }
        catch(...)
        {
            error = std::current_exception();
            isAtEnd = true;
        }
        lock.lock();
        if(buffer.size > 0) // also the data before an error
        {
            part.buffers.push_back(std::move(buffer));
            this->changed.notify_all();
        }
    }
    lock.unlock();
    source.reset(); // It must not outlive the reader, because it keeps the file open.
    lock.lock();
    part.error = error;
    part.isDone = true;
    this->changed.notify_all();
}

void NPartSource::StartParts()
{
    while(this->nextIndex < this->partCount && this->parts.size() < this->maxAhead)
    {
        const auto part = std::make_shared<NPart>();
        part->index = this->nextIndex;
        const bool isStarted = NSpareThreads::TryStart([shared = this->state, part]
                                                       {
                                                           shared->Unpack(*part);
                                                       });
        // Without another thread, this one unpacks the first part.
        if(!isStarted && !this->parts.empty())
        {
            break;
        }
        this->parts.push_back(part);
        this->nextIndex++;
    }
}

void NPartSource::Advance()
{
    const std::shared_ptr<NPart> part = this->parts.front();
    std::unique_lock lock(this->state->mutex);
    if(this->current.data)
    {
        this->state->freeBuffers.push_back(std::move(this->current));
    }
    this->current = {};
    this->position = 0;
    if(!part->isTaken)
    {
        part->isTaken = true;
        part->isDone = true; // There is no other thread to wait for.
        lock.unlock();
        this->source = this->state->open(part->index);
        return;
    }
    this->state->changed.wait(lock, [&part]
                              {
                                  return part->isDone || !part->buffers.empty();
                              });
    if(!part->buffers.empty())
    {
        this->current = std::move(part->buffers.front());
        part->buffers.pop_front();
        return;
    }
    if(part->error)
    {
        std::rethrow_exception(part->error);
    }
    this->parts.pop_front();
}

size_t NPartSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && size > 0)
    {
        if(this->position < this->current.size)
        {
            count = std::min(size, this->current.size - this->position);
            std::memcpy(out, this->current.data.get() + this->position, count);
            this->position += count;
            continue;
        }
        StartParts();
        if(this->source)
        {
            count = this->source->Read(out, size);
            if(count == 0)
            {
                this->source.reset();
                this->parts.pop_front();
            }
        }
        else if(!this->parts.empty())
        {
            Advance();
        }
        else
        {
            break;
        }
    }
    return count;
}

}
