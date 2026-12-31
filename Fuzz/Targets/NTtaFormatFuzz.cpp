#include "NFuzzArchive.h"
#include "NTtaFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NTtaFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
