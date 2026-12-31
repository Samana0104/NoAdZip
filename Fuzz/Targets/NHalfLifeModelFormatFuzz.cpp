#include "NFuzzArchive.h"
#include "NHalfLifeModelFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NHalfLifeModelFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
