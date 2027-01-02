#include "NFuzzArchive.h"
#include "NTnefFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NTnefFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
