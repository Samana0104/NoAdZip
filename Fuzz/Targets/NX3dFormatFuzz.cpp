#include "NFuzzArchive.h"
#include "NX3dFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NX3dFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
