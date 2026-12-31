#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The encryption around a disk image of macOS (version 2, since Mac OS X 10.4)
class NDmgCipher final
{
public:
    NDmgCipher() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // The image inside, as a file. Uses the password of the file. Throws WRONG_PASSWORD if it does not fit.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
