#include "NFuzzArchive.h"
#include "NStlFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NStlFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
