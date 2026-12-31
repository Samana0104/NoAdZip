#include "NFuzzArchive.h"
#include "NRarFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NRarFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
