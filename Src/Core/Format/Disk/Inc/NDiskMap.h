#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Maps the bytes of a disk to ranges of files, packed blocks, or repeated patterns of four bytes.
// Only the map is in memory, never the whole disk.
class NDiskMap final
{
public:
    // Unpacks a block. size: of the plain data, where a shorter result counts as damaged
    using NUnpack = std::function<std::vector<quint8>(const QByteArray& packed, size_t size)>;

    NDiskMap(NFileReaderPtr file, quint64 size);

    // All of these add to the end of the disk.
    void AddData(quint64 offset, quint64 count);
    void AddFill(quint64 count, quint32 pattern = 0);
    // The same place of the disk that this one is based on. Zeros if there is none, or behind its end
    void AddBase(quint64 count);
    // A part of another file
    void AddOther(const NFileReaderPtr& other, quint64 offset, quint64 count);
    // The first bytes of a block that is packed
    void AddPacked(const NExtent& packed, quint64 blockSize, quint64 count);

    void SetBase(NFileReaderPtr disk);
    void SetUnpack(NUnpack newUnpack);
    void SetChecksum(quint32 checksum);
    [[nodiscard]] quint64 Remaining() const;
    // The disk as a file. Nothing can be added afterwards.
    [[nodiscard]] NFileReaderPtr MakeDisk();
    // Shows the files on the disk, or the disk as one file.
    [[nodiscard]] NArchiveReaderPtr Finish();

private:
    enum class NKind : quint8
    {
        DATA,
        FILL,
        PACKED
    };
    struct NRun
    {
        quint64 start = 0;  // on the disk
        quint64 offset = 0; // in the file
        quint64 size = 0;
        quint32 source = 0;    // the number of the file, or the size of packed data
        quint32 pattern = 0;   // of FILL
        quint32 blockSize = 0; // of PACKED
        NKind kind = NKind::DATA;
    };
    // The last blocks that were unpacked
    struct NCache
    {
        std::mutex mutex;
        std::list<std::pair<quint64, std::shared_ptr<const std::vector<quint8>>>> blocks;
    };

    void Add(NRun run);
    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t wanted) const;
    [[nodiscard]] std::shared_ptr<const std::vector<quint8>> GetBlock(const NRun& run) const;

    std::vector<NFileReaderPtr> files; // The first one is the image itself.
    NFileReaderPtr base;
    quint32 baseNumber = 0;
    NUnpack unpack;
    std::unique_ptr<NCache> cache;
    quint64 size;
    quint64 left;
    std::vector<NRun> runs;
    std::optional<quint32> crc;
};

}
