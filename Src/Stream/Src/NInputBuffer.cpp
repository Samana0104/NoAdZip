#include "NInputBuffer.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NMemoryGuard.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BUFFER_SIZE = 256 * 1024;
constexpr ptrdiff_t MAX_OVERRUN = 32;                                     // how far a decoder may read past the end before CheckEnd
constexpr size_t PADDING = NInputBuffer::MIN_AVAILABLE + 2 * MAX_OVERRUN; // zero bytes after the end

}

NInputBuffer::NInputBuffer(NSourcePtr source)
    : source(std::move(source))
    , buffer(std::make_unique_for_overwrite<quint8[]>(KEPT_SIZE + BUFFER_SIZE + PADDING))
{
    std::memset(this->buffer.get(), 0, KEPT_SIZE);
    this->pos = this->buffer.get() + KEPT_SIZE;
    this->end = this->pos;
}

void NInputBuffer::Refill()
{
    if(this->isSourceEnd)
    {
        if(this->pos - this->end > MAX_OVERRUN)
        {
            ThrowDamaged();
        }
        return;
    }

    quint8* start = this->buffer.get() + KEPT_SIZE;
    NMemoryGuard::Allow(start, BUFFER_SIZE + PADDING);
    size_t size = static_cast<size_t>(this->end - this->pos);
    this->bufferOffset += static_cast<quint64>(this->pos - start);
    std::memmove(start - KEPT_SIZE, this->pos - KEPT_SIZE, size + KEPT_SIZE);
    // Read what one call gives instead of filling the whole buffer, so small streams stay fast.
    while(size < MIN_AVAILABLE && !this->isSourceEnd)
    {
        const size_t count = this->source->Read(start + size, BUFFER_SIZE - size);
        size += count;
        this->isSourceEnd = count == 0;
    }
    std::memset(start + size, 0, PADDING);
    NMemoryGuard::Forbid(start + size + PADDING, BUFFER_SIZE - size); // old data
    this->pos = start;
    this->end = start + size;
}

void NInputBuffer::CheckEnd() const
{
    if(this->pos > this->end)
    {
        ThrowDamaged();
    }
}

bool NInputBuffer::IsAtEnd()
{
    Fill();
    return this->pos >= this->end;
}

quint8 NInputBuffer::ReadU8()
{
    quint8 value = 0;
    ReadExact(&value, sizeof(value));
    return value;
}

quint16 NInputBuffer::ReadLe16()
{
    std::array<quint8, sizeof(quint16)> bytes;
    ReadExact(bytes.data(), bytes.size());
    const quint16 value = qFromLittleEndian<quint16>(bytes.data());
    return value;
}

quint32 NInputBuffer::ReadLe32()
{
    std::array<quint8, sizeof(quint32)> bytes;
    ReadExact(bytes.data(), bytes.size());
    const quint32 value = qFromLittleEndian<quint32>(bytes.data());
    return value;
}

quint64 NInputBuffer::ReadLe64()
{
    std::array<quint8, sizeof(quint64)> bytes;
    ReadExact(bytes.data(), bytes.size());
    const quint64 value = qFromLittleEndian<quint64>(bytes.data());
    return value;
}

quint32 NInputBuffer::ReadBe32()
{
    std::array<quint8, sizeof(quint32)> bytes;
    ReadExact(bytes.data(), bytes.size());
    const quint32 value = qFromBigEndian<quint32>(bytes.data());
    return value;
}

void NInputBuffer::ReadExact(quint8* out, size_t size)
{
    size_t done = 0;
    while(done < size)
    {
        const size_t count = ReadSome(out + done, size - done);
        if(count == 0)
        {
            ThrowDamaged();
        }
        done += count;
    }
}

size_t NInputBuffer::ReadSome(quint8* out, size_t size)
{
    CheckEnd();
    Fill();
    const size_t count = std::min(size, static_cast<size_t>(this->end - this->pos));
    std::memcpy(out, this->pos, count);
    this->pos += count;
    return count;
}

void NInputBuffer::Skip(quint64 size)
{
    CheckEnd();
    const quint64 buffered = std::min<quint64>(size, static_cast<quint64>(this->end - this->pos));
    this->pos += buffered;
    if(size > buffered)
    {
        this->source->Skip(size - buffered);
        this->bufferOffset += size - buffered;
    }
}

QByteArray NInputBuffer::ReadBytes(size_t size)
{
    QByteArray data;
    while(static_cast<size_t>(data.size()) < size)
    {
        // Grow step by step, so a wrong size in a damaged file does not reserve a lot of memory.
        const size_t step = std::min(size - static_cast<size_t>(data.size()), BUFFER_SIZE);
        const qsizetype oldSize = data.size();
        data.resize(oldSize + static_cast<qsizetype>(step));
        ReadExact(reinterpret_cast<quint8*>(data.data()) + oldSize, step);
    }
    return data;
}

NInputPtr MakeInput(NSourcePtr source)
{
    NInputPtr input = std::make_shared<NInputBuffer>(std::move(source));
    return input;
}

}
