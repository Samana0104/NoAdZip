#include "NFuzzArchive.h"
#include "NInnoFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NInnoFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size }, QStringLiteral("a"));
    return 0;
}
