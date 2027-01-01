#include "NFuzzArchive.h"
#include "NMpegFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMpegFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
