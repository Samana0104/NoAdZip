#include "NFuzzArchive.h"
#include "NShieldFormat.h"

// InstallShield: old and new lists, blocks, split files, and setup programs
extern "C" int LLVMFuzzerTestOneInput(const quint8* const data, const size_t size)
{
    NoAdZip::NFuzzArchive::Run(NoAdZip::NShieldFormat(), { data, size });
    return 0;
}
