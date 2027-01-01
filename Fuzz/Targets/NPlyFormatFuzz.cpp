#include "NFuzzArchive.h"
#include "NPlyFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NPlyFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
