#include "NFuzzArchive.h"
#include "NNeroFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NNeroFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
