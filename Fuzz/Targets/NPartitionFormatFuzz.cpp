#include "NFuzzArchive.h"
#include "NPartitionFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NPartitionFormat FORMAT;
    NFuzzArchive::RunBlocks(FORMAT, { data, size });
    return 0;
}
