#include "NFuzzArchive.h"
#include "NGameMakerFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NGameMakerFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
