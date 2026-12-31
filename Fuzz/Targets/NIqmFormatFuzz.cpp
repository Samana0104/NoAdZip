#include "NFuzzArchive.h"
#include "NIqmFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NIqmFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
