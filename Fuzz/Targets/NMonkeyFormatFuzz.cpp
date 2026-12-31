#include "NFuzzArchive.h"
#include "NMonkeyFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMonkeyFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
