#include "NFuzzArchive.h"
#include "NWrappedFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWrappedFormat FORMAT;
    NFuzzArchive::RunBlocks(FORMAT, { data, size });
    return 0;
}
