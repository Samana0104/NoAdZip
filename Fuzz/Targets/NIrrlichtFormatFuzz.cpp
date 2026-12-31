#include "NFuzzArchive.h"
#include "NIrrlichtFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NIrrlichtFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
