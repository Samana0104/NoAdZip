#pragma once

#include <QtGlobal>

#include "NPackLevel.h"

namespace NoAdZip
{

// Packs a part of a WIM image or a help file with LZX. The parts do not depend on each other.
class NLzxBlock final
{
public:
    NLzxBlock() = delete;

    static constexpr size_t MAX_SIZE = 32 * 1024; // of a chunk of an image
    static constexpr size_t FRAME_SIZE = 32 * 1024;
    static constexpr size_t HELP_FRAMES = 2; // in a part of a help file, which is also the size of the window

    // For images. Returns no bytes if the data does not get smaller.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);
    // For help files. Returns the packed data of each frame. Together they can be larger than the data.
    [[nodiscard]] static std::vector<std::vector<quint8>> PackHelp(std::span<const quint8> data, NPackLevel level);
};

}
