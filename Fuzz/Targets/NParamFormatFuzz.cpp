#include "NFuzzArchive.h"
#include "NParamFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NParamFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
