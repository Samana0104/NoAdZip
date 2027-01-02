#include "NFuzzArchive.h"
#include "NVeraFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NVeraFormat FORMAT;
    NFuzzArchive::RunBlocks(FORMAT, { data, size });
    return 0;
}
