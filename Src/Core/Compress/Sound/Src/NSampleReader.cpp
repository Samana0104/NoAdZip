#include "NSampleReader.h"

#include <QtEndian>

namespace NoAdZip
{

NSampleReader::NSampleReader(NSourcePtr source, const NSoundFormat& format)
    : source(std::move(source))
    , channels(format.channels)
    , sampleSize(format.GetSampleSize())
    , zero(format.isDsd ? 0 : UNSIGNED_ZERO)
{
}

NSampleReader::NSamples NSampleReader::Read(size_t count)
{
    this->bytes.resize(count * this->channels * this->sampleSize);
    const size_t size = this->source->ReadFully(this->bytes.data(), this->bytes.size());
    NSamples samples(size / this->sampleSize / this->channels * this->channels);
    const quint8* pos = this->bytes.data();
    for(qint32& sample : samples)
    {
        switch(this->sampleSize)
        {
        case 1:
            sample = *pos - this->zero;
            break;
        case 2:
            sample = qFromLittleEndian<qint16>(pos);
            break;
        case 3:
            sample = qFromLittleEndian<quint16>(pos) | static_cast<qint8>(pos[2]) * 0x10000;
            break;
        default:
            sample = qFromLittleEndian<qint32>(pos);
            break;
        }
        pos += this->sampleSize;
    }
    return samples;
}

}
