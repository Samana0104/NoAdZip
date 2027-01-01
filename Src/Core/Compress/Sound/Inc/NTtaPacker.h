#pragma once

#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound into the frames of True Audio. Each frame can be packed on its own. There are no levels.
class NTtaPacker final
{
public:
    NTtaPacker() = delete;

    // Without the checksum at the end
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const qint32> samples, const NSoundFormat& format);
};

}
