#pragma once

#include <QtTypes>

#include "NPackLevel.h"

namespace NoAdZip
{

// The best method of the Disk Masher System: matches in 8 KB and two Huffman codes. Each track stands alone here.
class NMasherPacker final
{
public:
    NMasherPacker() = delete;

    static constexpr quint8 METHOD = 6;
    static constexpr quint8 FLAGS = 2; // has codes

    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> track, NPackLevel level);
};

}
