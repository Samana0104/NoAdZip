#include "NFuzzArchive.h"
#include "NGltfFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NGltfFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
