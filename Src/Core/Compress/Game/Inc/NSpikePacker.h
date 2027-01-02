#pragma once

#include <QtTypes>

#include "NPackLevel.h"

namespace NoAdZip
{

// Packs a file for the games of Danganronpa.
class NSpikePacker final
{
public:
    NSpikePacker() = delete;

    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);
};

}
