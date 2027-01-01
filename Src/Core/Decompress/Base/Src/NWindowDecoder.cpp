#include "NWindowDecoder.h"

#include "NMemoryGuard.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_HISTORY_SIZE = 2ULL * 1024 * 1024 * 1024;
constexpr size_t FIRST_CAPACITY = 256 * 1024;
constexpr size_t MIN_CHUNK_SIZE = 256 * 1024; // room for new data after the history

}

NWindowDecoder::NWindowDecoder(quint64 historySize, size_t maxStep)
{
    ResetWindow(historySize, maxStep);
}

void NWindowDecoder::ResetWindow(quint64 newHistorySize, size_t newMaxStep)
{
    if(newHistorySize > MAX_HISTORY_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->historySize = static_cast<size_t>(newHistorySize);
    this->maxCapacity = this->historySize + std::max(MIN_CHUNK_SIZE, this->historySize / 2);
    this->writePos = 0;
    this->readPos = 0;
    if(newMaxStep > this->maxStep || this->capacity > this->maxCapacity)
    {
        this->maxStep = newMaxStep;
        this->buffer.reset();
        this->window = nullptr;
        this->capacity = 0;
    }
    this->writeLimit = this->capacity;
}

size_t NWindowDecoder::Read(quint8* out, size_t size)
{
    while(this->readPos == this->writePos)
    {
        if(this->isFinished)
        {
            return 0;
        }
        if(this->writePos >= this->writeLimit)
        {
            MakeRoom();
        }
        Decode();
        NMemoryGuard::Require(this->writePos <= this->writeLimit + this->maxStep);
    }
    const size_t count = std::min(size, this->writePos - this->readPos);
    std::memcpy(out, this->window + this->readPos, count);
    this->readPos += count;
    return count;
}

void NWindowDecoder::CopyMatchOrZeros(size_t distance, size_t length)
{
    if(distance > this->writePos)
    {
        const size_t zeroCount = std::min(length, distance - this->writePos);
        std::memset(this->window + this->writePos, 0, zeroCount);
        this->writePos += zeroCount;
        length -= zeroCount;
    }
    if(length > 0)
    {
        CopyMatch(distance, length);
    }
}

void NWindowDecoder::MakeRoom()
{
    if(this->capacity < this->maxCapacity)
    {
        size_t newCapacity = std::max(FIRST_CAPACITY, this->capacity * 2);
        while(newCapacity <= this->writePos)
        {
            newCapacity *= 2; // a single step can be larger than the buffer
        }
        Allocate(std::min(newCapacity, this->maxCapacity));
    }
    if(this->writePos >= this->capacity)
    {
        const size_t move = (this->writePos - this->historySize) / MOVE_ALIGNMENT * MOVE_ALIGNMENT;
        this->writePos -= move;
        this->readPos = this->writePos;
        std::memmove(this->window, this->window + move, this->writePos);
    }
    this->writeLimit = this->capacity;
}

void NWindowDecoder::Allocate(size_t newCapacity)
{
    auto newBuffer = std::make_unique_for_overwrite<quint8[]>(std::max(newCapacity, this->writePos) + this->maxStep + COPY_SLACK);
    if(this->writePos > 0)
    {
        std::memcpy(newBuffer.get(), this->window, this->writePos);
    }
    this->buffer = std::move(newBuffer);
    this->window = this->buffer.get();
    this->capacity = newCapacity;
}

}
