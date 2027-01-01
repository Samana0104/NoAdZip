#pragma once

#include <QtTypes>

namespace NoAdZip
{

// ADC, the oldest method of macOS disk images
class NAdcBlock final
{
public:
    NAdcBlock() = delete;

    // Fills out completely. Throws DAMAGED if there is less data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
