#include "NFuzzArchive.h"
#include "NShortenFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NShortenFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
