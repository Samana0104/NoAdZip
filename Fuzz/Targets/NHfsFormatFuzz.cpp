#include "NFuzzArchive.h"
#include "NHfsFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NHfsFormat FORMAT;
    NFuzzArchive::RunBlocks(FORMAT, { data, size });
    return 0;
}
