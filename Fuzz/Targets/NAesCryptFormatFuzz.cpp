#include "NAesCryptFormat.h"
#include "NFuzzArchive.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NAesCryptFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size }, QStringLiteral("a"));
    return 0;
}
