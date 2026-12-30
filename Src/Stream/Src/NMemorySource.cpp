#include "NMemorySource.h"

namespace NoAdZip
{

NMemorySource::NMemorySource(QByteArray data)
    : data(std::move(data))
{
}

size_t NMemorySource::Read(quint8* out, size_t size)
{
    const size_t count = std::min(size, static_cast<size_t>(this->data.size()) - this->pos);
    std::memcpy(out, this->data.constData() + this->pos, count);
    this->pos += count;
    return count;
}

bool NMemorySource::IsReady() const
{
    return true;
}

}
