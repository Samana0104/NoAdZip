#include "NFuzzArchive.h"
#include "NWebFontFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NWebFontFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
