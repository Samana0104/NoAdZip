#include "NFuzzArchive.h"
#include "NMd5Format.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMd5Format FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
