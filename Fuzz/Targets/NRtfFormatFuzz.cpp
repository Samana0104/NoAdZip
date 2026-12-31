#include "NFuzzArchive.h"
#include "NRtfFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NRtfFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
