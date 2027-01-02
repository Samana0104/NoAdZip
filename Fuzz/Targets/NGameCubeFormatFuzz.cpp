#include "NFuzzArchive.h"
#include "NGameCubeFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NGameCubeFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
