#pragma once

#include "NUsdLayer.h"

namespace NoAdZip
{

// The binary form of Universal Scene Description: packed tables, and values that are read when they are needed
class NUsdCrate final
{
public:
    static constexpr QByteArrayView MAGIC{ "PXR-USDC" };

    NUsdCrate() = delete;

    [[nodiscard]] static std::vector<NUsdPrim> Read(const NFileReaderPtr& file);
};

}
