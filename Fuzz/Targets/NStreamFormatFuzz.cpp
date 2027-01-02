#include "NFuzzArchive.h"
#include "NStreamFormat.h"

using namespace NoAdZip;

// Every method for single files, and the tar, cpio, and Apple archives in them
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NStreamFormat FORMAT;
    NFuzzArchive::Run(FORMAT, { data, size });
    return 0;
}
