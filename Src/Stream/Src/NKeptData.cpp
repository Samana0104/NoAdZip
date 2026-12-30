#include "NKeptData.h"

#include "NArchiveError.h"
#include "NSystemMemory.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_SIZE = 1024 * 1024;
constexpr quint64 MAX_KEPT_SIZE = 2ULL * 1024 * 1024 * 1024;
constexpr quint64 MEMORY_PART = 4; // use at most one 4th of the memory

}

NKeptData::NKeptData()
    : maxSize(std::min(MAX_KEPT_SIZE, NSystemMemory::GetSize() / MEMORY_PART))
{
}

std::span<quint8> NKeptData::GetRoom()
{
    if(!this->isDropped && this->size >= this->maxSize)
    {
        this->isDropped = true;
        this->chunks.clear();
        this->chunks.shrink_to_fit();
    }
    std::span<quint8> room;
    if(!this->isDropped)
    {
        const size_t used = static_cast<size_t>(this->size % CHUNK_SIZE);
        if(this->size / CHUNK_SIZE == this->chunks.size())
        {
            this->chunks.push_back(std::make_unique_for_overwrite<quint8[]>(CHUNK_SIZE));
        }
        room = std::span(this->chunks.back().get() + used, CHUNK_SIZE - used);
    }
    return room;
}

void NKeptData::Advance(size_t count)
{
    this->size += count;
}

bool NKeptData::IsComplete() const
{
    return !this->isDropped;
}

quint64 NKeptData::GetSize() const
{
    return this->size;
}

std::span<const quint8> NKeptData::GetPart(quint64 offset) const
{
    const size_t start = static_cast<size_t>(offset % CHUNK_SIZE);
    const size_t count = static_cast<size_t>(std::min<quint64>(CHUNK_SIZE - start, this->size - offset));
    return std::span<const quint8>(this->chunks[static_cast<size_t>(offset / CHUNK_SIZE)].get() + start, count);
}

NKeepingSource::NKeepingSource(NSourcePtr source, NKeptDataPtr data)
    : source(std::move(source))
    , data(std::move(data))
{
}

size_t NKeepingSource::Read(quint8* out, size_t size)
{
    const std::span<quint8> room = this->data->GetRoom();
    size_t count = 0;
    if(room.empty())
    {
        count = this->source->Read(out, size);
    }
    else
    {
        count = this->source->Read(room.data(), std::min(size, room.size()));
        std::memcpy(out, room.data(), count);
        this->data->Advance(count);
    }
    return count;
}

void NKeepingSource::Skip(quint64 size)
{
    while(size > 0)
    {
        const std::span<quint8> room = this->data->GetRoom();
        if(room.empty())
        {
            this->source->Skip(size);
            break;
        }
        const size_t count = this->source->Read(room.data(), static_cast<size_t>(std::min<quint64>(size, room.size())));
        if(count == 0)
        {
            ThrowDamaged();
        }
        this->data->Advance(count);
        size -= count;
    }
}

NKeptSource::NKeptSource(std::shared_ptr<const NKeptData> data, quint64 offset, quint64 size)
    : data(std::move(data))
    , offset(offset)
    , leftSize(size)
{
}

size_t NKeptSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    if(this->leftSize > 0)
    {
        const std::span<const quint8> part = this->data->GetPart(this->offset);
        count = static_cast<size_t>(std::min<quint64>({ size, part.size(), this->leftSize }));
        std::memcpy(out, part.data(), count);
        this->offset += count;
        this->leftSize -= count;
    }
    return count;
}

void NKeptSource::Skip(quint64 size)
{
    if(size > this->leftSize)
    {
        ThrowDamaged();
    }
    this->offset += size;
    this->leftSize -= size;
}

bool NKeptSource::IsReady() const
{
    return true;
}

}
