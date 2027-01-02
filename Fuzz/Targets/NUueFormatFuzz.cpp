#include "NFuzzArchive.h"
#include "NUueFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NUueFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
