#include "NFuzzArchive.h"
#include "NWavpackFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWavpackFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
