#include "NFuzzArchive.h"
#include "NQuakeModelFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NQuakeModelFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
