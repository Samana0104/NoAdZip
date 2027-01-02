#include <QtEndian>

#include "NArchiveError.h"
#include "NFaxDecoder.h"

using namespace NoAdZip;

// First the kind, the width and the height (16 bits each), then the data
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr size_t HEAD_SIZE = 5;
    constexpr quint8 KINDS = 3;
    constexpr quint8 ALIGNED = 0x80;
    if(size < HEAD_SIZE)
    {
        return 0;
    }
    try
    {
        NFaxDecoder decoder({ data + HEAD_SIZE, size - HEAD_SIZE }, { .kind = static_cast<NFaxDecoder::NKind>((data[0] & ~ALIGNED) % KINDS),
                                                                      .width = qFromLittleEndian<quint16>(data + 1),
                                                                      .height = qFromLittleEndian<quint16>(data + 3),
                                                                      .isByteAligned = (data[0] & ALIGNED) != 0 });
        static_cast<void>(decoder.Decode());
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
