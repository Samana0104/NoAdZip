#include "NFuzzArchive.h"
#include "NUnrealFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NUnrealFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
