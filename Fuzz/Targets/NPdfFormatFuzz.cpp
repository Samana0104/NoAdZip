#include "NFuzzArchive.h"
#include "NPdfFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NPdfFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size }, QStringLiteral("password"));
    return 0;
}
