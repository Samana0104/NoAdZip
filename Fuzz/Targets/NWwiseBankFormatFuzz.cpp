#include "NFuzzArchive.h"
#include "NWwiseBankFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWwiseBankFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
