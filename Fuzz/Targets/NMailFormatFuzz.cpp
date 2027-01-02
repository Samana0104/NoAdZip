#include "NFuzzArchive.h"
#include "NMailFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMailFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
