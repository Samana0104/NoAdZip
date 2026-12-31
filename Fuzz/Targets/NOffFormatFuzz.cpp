#include "NFuzzArchive.h"
#include "NOffFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NOffFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
