#include "NDiscJugglerFormat.h"
#include "NFuzzArchive.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NDiscJugglerFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
