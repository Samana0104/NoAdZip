#include "NFuzzArchive.h"
#include "NSwitchFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NSwitchFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
