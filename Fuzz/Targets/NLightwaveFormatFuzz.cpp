#include "NFuzzArchive.h"
#include "NLightwaveFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NLightwaveFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
