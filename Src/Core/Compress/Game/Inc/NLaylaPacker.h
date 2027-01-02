#pragma once

#include <QtTypes>

#include "NPackLevel.h"

namespace NoAdZip
{

// Packs a file as CRILAYLA, for games with tools from CRI.
class NLaylaPacker final
{
public:
    NLaylaPacker() = delete;

    // Returns an empty list if the data is too small, or does not get smaller.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);
};

}
