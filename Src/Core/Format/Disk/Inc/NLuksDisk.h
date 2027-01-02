#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Partitions that Linux encrypts (LUKS 1 and 2). They need their password.
class NLuksDisk final
{
public:
    NLuksDisk() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    // The partition in its plain form. Throws UNSUPPORTED for ciphers other than AES.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
