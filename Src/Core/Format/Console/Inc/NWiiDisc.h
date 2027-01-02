#pragma once

#include "NDolphinImage.h"

namespace NoAdZip
{

// The partitions of a Wii disc. Their data is encrypted, and the user has to give the key (NKeyRing).
// Packed images (RVZ, WIA) have the data already decrypted, so these need no key.
class NWiiDisc final
{
public:
    struct NPartition
    {
        QString name;
        NFileReaderPtr data; // plain, without the hashes
    };

    NWiiDisc() = delete;

    [[nodiscard]] static std::vector<NPartition> ReadPartitions(const NDolphinImage::NDisc& disc);
};

}
