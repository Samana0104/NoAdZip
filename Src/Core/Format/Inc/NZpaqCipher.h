#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The encryption around a whole ZPAQ archive. The file looks random, so only its name says what it is.
class NZpaqCipher final
{
public:
    NZpaqCipher() = delete;

    // The archive inside, as a file. Uses the password of the file. It does not notice a wrong one.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
