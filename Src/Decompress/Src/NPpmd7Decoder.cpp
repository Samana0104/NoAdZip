#include "NPpmd7Decoder.h"

namespace NoAdZip
{

NPpmd7Decoder::NPpmd7Decoder(NInputPtr input, quint32 order, quint32 memorySize, quint64 size)
    : input(std::move(input))
    , range(*this->input)
    , leftSize(size)
{
    if(order < NPpmd7Model::MIN_ORDER || order > NPpmd7Model::MAX_ORDER || memorySize < NPpmd7Model::MIN_MEMORY || memorySize > NPpmd7Model::MAX_MEMORY)
    {
        ThrowDamaged();
    }
    this->model.Start(order, memorySize);
}

size_t NPpmd7Decoder::Read(quint8* out, size_t size)
{
    if(!this->isStarted)
    {
        this->range.Start();
        this->isStarted = true;
    }
    const size_t count = static_cast<size_t>(std::min<quint64>(size, this->leftSize));
    for(size_t index = 0; index < count; index++)
    {
        const int symbol = this->model.DecodeSymbol(this->range);
        if(symbol < 0)
        {
            ThrowDamaged();
        }
        out[index] = static_cast<quint8>(symbol);
    }
    this->leftSize -= count;
    return count;
}

}
