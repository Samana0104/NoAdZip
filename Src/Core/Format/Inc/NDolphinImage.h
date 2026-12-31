#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The packed disc images of emulators for the GameCube: RVZ, WIA, GCZ, and CISO
class NDolphinImage final
{
public:
    NDolphinImage() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // Returns the disc as it was before packing.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
