#include "NPpmd8Decoder.h"

namespace NoAdZip
{

NPpmd8Decoder::NPpmd8Decoder(NInputPtr input, quint64 size)
    : input(std::move(input))
    , range(*this->input)
    , leftSize(size)
{
}

void NPpmd8Decoder::Start()
{
    const quint32 settings = this->input->ReadLe16();
    const quint32 order = (settings & 0xF) + 1;
    const quint32 memorySize = (((settings >> 4) & 0xFF) + 1) << 20;
    const quint32 method = settings >> 12;
    if(order < NPpmd8Model::MIN_ORDER)
    {
        ThrowDamaged();
    }
    if(method > static_cast<quint32>(NPpmd8Model::NRestoreMethod::CUT_OFF))
    {
        ThrowUnsupported(QStringLiteral("PPMd %1").arg(method));
    }
    this->model.Start(order, memorySize, static_cast<NPpmd8Model::NRestoreMethod>(method));
    this->range.Start();
}

size_t NPpmd8Decoder::Read(quint8* out, size_t size)
{
    if(!this->isStarted)
    {
        Start();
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
