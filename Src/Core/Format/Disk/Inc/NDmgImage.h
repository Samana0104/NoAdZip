#pragma once

#include <QByteArray>
#include <QString>

#include "NFileReader.h"

namespace NoAdZip
{

// The disk in a packed image of macOS. It consists of chunks that are packed on their own, so any place can be read.
class NDmgImage final
{
public:
    static constexpr quint64 SECTOR = 512;
    struct NPartition
    {
        quint64 offset = 0;
        quint64 size = 0;
    };

    explicit NDmgImage(NFileReaderPtr file);
    NDmgImage(const NDmgImage&) = delete;
    NDmgImage& operator=(const NDmgImage&) = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // The disk as a file. Safe to use from several threads.
    [[nodiscard]] static NFileReaderPtr OpenDisk(const std::shared_ptr<NDmgImage>& image);
    [[nodiscard]] const std::vector<NPartition>& GetPartitions() const;

private:
    struct NChunk
    {
        quint64 start = 0; // on the disk
        quint64 size = 0;
        quint64 offset = 0; // in the file
        quint64 packedSize = 0;
        quint32 method = 0;
    };
    using NBlockPtr = std::shared_ptr<const std::vector<quint8>>;
    struct NKept
    {
        size_t chunk = 0;
        NBlockPtr block;
    };

    void ReadTable(const QByteArray& table, quint64 dataOffset);
    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t size);
    [[nodiscard]] NBlockPtr GetBlock(size_t index);
    [[nodiscard]] NBlockPtr Unpack(const NChunk& chunk) const;

    NFileReaderPtr file;
    std::vector<NChunk> chunks; // sorted by start. What they leave out is zero.
    std::vector<NPartition> partitions;
    quint64 diskSize = 0;
    std::mutex keptMutex;
    std::deque<NKept> kept; // the chunks that were used last, the newest first
    quint64 keptSize = 0;
};

}
