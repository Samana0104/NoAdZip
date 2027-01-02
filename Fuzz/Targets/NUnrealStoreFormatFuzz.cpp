#include "NFuzzArchive.h"
#include "NUnrealStoreFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NUnrealStoreFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
