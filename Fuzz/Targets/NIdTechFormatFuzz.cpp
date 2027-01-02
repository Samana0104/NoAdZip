#include "NFuzzArchive.h"
#include "NIdTechFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NIdTechFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
