#include "NFuzzArchive.h"
#include "NStuffItFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NStuffItFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
