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

    [[nodiscard]] static NFileReaderPtr MakeFile(std::span<const quint8> data);

    // Opens the archive, reads the list, and unpacks some of the data.
    static void Run(const NArchiveFormat& format, std::span<const quint8> data, const QString& password = {});

    // Disk images are mostly empty. An input holds only the sectors that are not: the number of a sector (16 bits), then its bytes, and so on.
    static void RunImage(const NArchiveFormat& format, std::span<const quint8> sectors);
    [[nodiscard]] static QByteArray PackImage(const QByteArray& image);

    // For larger images: their size (32 bits), the byte that fills them, then the number of a block (32 bits), its bytes, and so on
    // maxSize: for formats that have to read all of it
    static void RunBlocks(const NArchiveFormat& format, std::span<const quint8> blocks, quint64 maxSize = std::numeric_limits<quint32>::max());
    [[nodiscard]] static QByteArray PackBlocks(const QByteArray& image);

    static constexpr size_t BLOCK_SIZE = 4096;
    static constexpr size_t IMAGE_SIZE = 2 * 1024 * 1024;
    static constexpr size_t SECTOR_SIZE = 512;

private:
    using NReadAt = std::function<size_t(quint64 offset, quint8* out, size_t size)>;
    [[nodiscard]] static NFileReaderPtr MakeFile(quint64 size, const NReadAt& read);
    static void Run(const NArchiveFormat& format, const NFileReaderPtr& file);
};

}
