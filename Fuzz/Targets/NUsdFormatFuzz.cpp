#include "NFuzzArchive.h"
#include "NUsdFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NUsdFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
