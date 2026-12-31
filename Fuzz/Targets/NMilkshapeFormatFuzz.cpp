#include "NFuzzArchive.h"
#include "NMilkshapeFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMilkshapeFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
