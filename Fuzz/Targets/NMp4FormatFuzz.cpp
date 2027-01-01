#include "NFuzzArchive.h"
#include "NMp4Format.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NMp4Format FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
