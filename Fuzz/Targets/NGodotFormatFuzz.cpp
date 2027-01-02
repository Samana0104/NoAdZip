#include "NFuzzArchive.h"
#include "NGodotFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NGodotFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
