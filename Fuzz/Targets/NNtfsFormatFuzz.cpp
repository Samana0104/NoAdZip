#include "NFuzzArchive.h"
#include "NNtfsFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NNtfsFormat FORMAT;
    NFuzzArchive::RunImage(FORMAT, { data, size });
    return 0;
}
