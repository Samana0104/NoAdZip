#include "NFuzzArchive.h"
#include "NValveTextFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NValveTextFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
