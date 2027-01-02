#include "NFuzzArchive.h"
#include "NSpikeFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NSpikeFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
