#include "NFuzzArchive.h"
#include "NMediaDescriptorFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMediaDescriptorFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
