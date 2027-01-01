#pragma once

#include "NBlockUnpacker.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Packs one block with any of the methods that file systems use. The counterpart of NBlockUnpacker
class NBlockCompressor final
{
public:
    NBlockCompressor() = delete;

    // The result can be larger than the data. Empty if there is no way to pack with this method.
    [[nodiscard]] static std::vector<quint8> Pack(NBlockMethod method, std::span<const quint8> data, NPackLevel level);
};

}
