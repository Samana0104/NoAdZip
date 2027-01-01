#include "NFuzzArchive.h"
#include "NOpenGexFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NOpenGexFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
