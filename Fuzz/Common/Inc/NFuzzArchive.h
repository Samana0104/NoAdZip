#pragma once

#include <QByteArray>

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Opens made-up archives the way the app does, but only in memory.
class NFuzzArchive final
{
public:
    NFuzzArchive() = delete;

    // Opens the archive, reads the list, and unpacks some of the data.
    static void Run(const NArchiveFormat& format, std::span<const quint8> data);

    // Disk images are mostly empty. An input holds only the sectors that are not: the number of a sector (16 bits), then its bytes, and so on.
    static void RunImage(const NArchiveFormat& format, std::span<const quint8> sectors);
    [[nodiscard]] static QByteArray PackImage(const QByteArray& image);

    static constexpr size_t IMAGE_SIZE = 2 * 1024 * 1024;
    static constexpr size_t SECTOR_SIZE = 512;
};

}
