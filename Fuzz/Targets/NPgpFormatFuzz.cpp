#include "NFuzzArchive.h"
#include "NPgpFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NPgpFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size }, QStringLiteral("password"));
    return 0;
}
