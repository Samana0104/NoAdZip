#include "NFuzzArchive.h"
#include "NGravityFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NGravityFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
