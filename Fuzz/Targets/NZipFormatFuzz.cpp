#include "NFuzzArchive.h"
#include "NZipFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NZipFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
