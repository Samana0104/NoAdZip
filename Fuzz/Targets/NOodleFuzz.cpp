#include <QtEndian>

#include "NArchiveError.h"
#include "NOodleDecoder.h"

using namespace NoAdZip;

// First four bytes: the size of the plain data
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr size_t MAX_SIZE = 1024 * 1024;
    if(size < sizeof(quint32))
    {
        return 0;
    }
    try
    {
        static_cast<void>(NOodleDecoder::Unpack({ data + sizeof(quint32), size - sizeof(quint32) }, qFromLittleEndian<quint32>(data) % MAX_SIZE));
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
