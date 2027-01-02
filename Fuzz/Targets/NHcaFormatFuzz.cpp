#include "NFuzzArchive.h"
#include "NHcaFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NHcaFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
