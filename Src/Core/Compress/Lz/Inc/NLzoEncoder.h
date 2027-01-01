#pragma once

#include <QtTypes>

#include "NPackLevel.h"

namespace NoAdZip
{

// Blocks of LZO1X, the counterpart of NLzoBlock
class NLzoEncoder final
{
public:
    NLzoEncoder() = delete;

    [[nodiscard]] static std::vector<quint8> PackBlock(std::span<const quint8> data, NPackLevel level);
};

}
