#include "NFuzzArchive.h"
#include "NRhinoFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NRhinoFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
