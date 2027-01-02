#include "NFuzzArchive.h"
#include "NWwiseFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWwiseFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
