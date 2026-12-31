#pragma once

#include "NUsdLayer.h"

namespace NoAdZip
{

// The text form of Universal Scene Description
class NUsdText final
{
public:
    static constexpr QByteArrayView MAGIC{ "#usda " };

    NUsdText() = delete;

    [[nodiscard]] static std::vector<NUsdPrim> Read(const NFileReaderPtr& file);
};

}
