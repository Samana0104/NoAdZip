#include "NFuzzArchive.h"
#include "NSacdFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NSacdFormat FORMAT;
    NFuzzArchive::RunImage(FORMAT, { data, size });
    return 0;
}
