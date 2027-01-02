#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The packed disc images of emulators for the GameCube and the Wii: RVZ, WIA, GCZ, and CISO
class NDolphinImage final
{
public:
    static constexpr QByteArrayView WII_MAGIC{ "\x5D\x1C\x9E\xA3" };

    struct NDisc
    {
        NFileReaderPtr data;
        // The data of the partitions of a Wii disc, by their place on the disc. RVZ and WIA keep it decrypted and without hashes.
        std::map<quint64, NFileReaderPtr> plainParts;
    };

    NDolphinImage() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // Returns the disc as it was before packing.
    [[nodiscard]] static NDisc Open(const NFileReaderPtr& file);
};

}
