#include "NFuzzArchive.h"
#include "NMobiFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMobiFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
