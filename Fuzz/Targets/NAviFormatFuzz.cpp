#include "NFuzzArchive.h"
#include "NAviFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NAviFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
