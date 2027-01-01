#include "NFuzzArchive.h"
#include "NVolumeFormat.h"

using namespace NoAdZip;

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr quint64 MAX_SIZE = 16 * 1024 * 1024;
    static const NVolumeFormat FORMAT(NVolumeKind::JFFS2);
    NFuzzArchive::RunBlocks(FORMAT, { data, size }, MAX_SIZE);
    return 0;
}
