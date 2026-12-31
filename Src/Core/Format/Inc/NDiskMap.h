#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Map logical disk bytes to file ranges or repeated four-byte patterns.
// Keep the map, never the expanded image, in memory.
class NDiskMap final
{
public:
    NDiskMap(NFileReaderPtr file, quint64 size);
    void AddData(quint64 offset, quint64 count);
    void AddFill(quint64 count, quint32 pattern = 0);
    void SetChecksum(quint32 checksum);
    [[nodiscard]] quint64 Remaining() const;
    // Shows the files on the disk, or the disk as one file.
    [[nodiscard]] NArchiveReaderPtr Finish();

private:
    struct NRun
    {
        quint64 start; // on the disk
        quint64 offset;
        quint64 size;
        std::optional<quint32> pattern;
    };

    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t wanted) const;

    NFileReaderPtr file;
    quint64 size;
    quint64 left;
    std::vector<NRun> runs;
    std::optional<quint32> crc;
};

}
