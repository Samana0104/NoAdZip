#include "NFuzzArchive.h"
#include "NPythonFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NPythonFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
