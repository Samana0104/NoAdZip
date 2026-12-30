#include "NWordSwapSource.h"

#include <QtEndian>

namespace NoAdZip
{

NWordSwapSource::NWordSwapSource(NSourcePtr source, size_t wordSize)
    : source(std::move(source))
    , wordSize(wordSize)
    , words(BUFFER_WORDS)
{
}

size_t NWordSwapSource::Read(quint8* out, size_t size)
{
    auto* bytes = reinterpret_cast<quint8*>(this->words.data());
    if(this->readPos == this->endPos)
    {
        const size_t count = this->source->ReadFully(bytes, this->words.size() * sizeof(quint32));
        this->endPos = (count + this->wordSize - 1) / this->wordSize * this->wordSize;
        std::memset(bytes + count, 0, this->endPos - count);
        if(this->wordSize == sizeof(quint16))
        {
            qbswap<sizeof(quint16)>(bytes, static_cast<qsizetype>(this->endPos / sizeof(quint16)), bytes);
        }
        else
        {
            qbswap<sizeof(quint32)>(bytes, static_cast<qsizetype>(this->endPos / sizeof(quint32)), bytes);
        }
        this->readPos = 0;
    }
    const size_t count = std::min(size, this->endPos - this->readPos);
    std::memcpy(out, bytes + this->readPos, count);
    this->readPos += count;
    return count;
}

}
