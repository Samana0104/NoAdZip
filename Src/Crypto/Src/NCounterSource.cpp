#include "NCounterSource.h"

namespace NoAdZip
{

NCounterSource::NCounterSource(NSourcePtr source, std::unique_ptr<NBlockCipher> cipher, NCounterStream::NCounterKind kind)
    : source(std::move(source))
    , stream(std::move(cipher), kind)
{
}

size_t NCounterSource::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, size);
    this->stream.Apply(out, count);
    return count;
}

}
