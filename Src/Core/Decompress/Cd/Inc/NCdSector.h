#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The parts of a CD sector that can be calculated, which packed images leave out
class NCdSector final
{
public:
    NCdSector() = delete;

    static constexpr size_t SIZE = 2352;
    static constexpr size_t DATA_SIZE = 2048;
    static constexpr std::array<quint8, 12> SYNC{ 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    static constexpr size_t MODE_START = 15; // behind the time

    // Writes the mark at the start and the error correction at the end.
    static void Restore(std::span<quint8, SIZE> sector);

    // Makes a sector of mode 1 around the data that is already at its place. frame: sectors since the start of the disc,
    // which is 150 of them in front of the first track
    static void Make(std::span<quint8, SIZE> sector, quint64 frame);
    static constexpr size_t MODE_1_DATA_START = 16;

    // Where the 2048 bytes of a file are in the sector
    [[nodiscard]] static size_t GetDataStart(std::span<const quint8, SIZE> sector);
};

}
