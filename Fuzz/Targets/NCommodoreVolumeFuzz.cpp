#include "NFuzzArchive.h"
#include "NVolumeFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NVolumeFormat FORMAT(NVolumeKind::COMMODORE);
    NFuzzArchive::RunBlocks(FORMAT, { data, size });
    return 0;
}
