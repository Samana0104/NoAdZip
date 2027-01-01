#include "NFuzzArchive.h"
#include "NWaveFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWaveFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
