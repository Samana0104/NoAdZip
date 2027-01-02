#include "NByteSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SKIP_BUFFER_SIZE = 64 * 1024;

}

void NByteSource::Skip(quint64 size)
{
    std::vector<quint8> buffer(static_cast<size_t>(std::min<quint64>(size, SKIP_BUFFER_SIZE)));
    while(size > 0)
    {
        const size_t count = Read(buffer.data(), static_cast<size_t>(std::min<quint64>(size, buffer.size())));
        if(count == 0)
        {
            ThrowDamaged();
        }
        size -= count;
    }
}

bool NByteSource::IsReady() const
{
    return false;
}

std::optional<NTakenPart> NByteSource::Take([[maybe_unused]] size_t size)
{
    return std::nullopt;
}

size_t NByteSource::ReadFully(quint8* out, size_t size)
{
    size_t done = 0;
    while(done < size)
    {
        const size_t count = Read(out + done, size - done);
        if(count == 0)
        {
            break;
        }
        done += count;
    }
    return done;
}

void NByteSource::ReadExact(quint8* out, size_t size)
{
    if(ReadFully(out, size) != size)
    {
        ThrowDamaged();
    }
}

}
