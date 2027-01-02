#include "NArchiveError.h"
#include "NJbig2Decoder.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr quint32 SIDE = 64;
    try
    {
        NJbig2Decoder decoder(SIDE, SIDE);
        decoder.Read({ data, size });
        static_cast<void>(decoder.GetPage().Cut(0, 0, SIDE, SIDE).Pack());
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
