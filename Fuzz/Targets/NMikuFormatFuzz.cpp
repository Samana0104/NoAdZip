#include "NFuzzArchive.h"
#include "NMikuFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMikuFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
