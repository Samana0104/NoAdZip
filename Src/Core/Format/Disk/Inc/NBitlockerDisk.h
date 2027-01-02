#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Drives that Windows encrypts (BitLocker). They need their password, or the recovery key with its 48 digits.
class NBitlockerDisk final
{
public:
    NBitlockerDisk() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    // The drive in its plain form
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
