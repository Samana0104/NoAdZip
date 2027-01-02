#include "NFuzzArchive.h"
#include "NIszFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NIszFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
