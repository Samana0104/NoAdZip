#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// A piece of a file in a disk image. Without an offset it is a hole, which is zero.
struct NDataRun
{
    std::optional<quint64> offset;
    quint64 size = 0;
};

// Gives the pieces of a file one after another.
class NRunSource final : public NByteSource
{
public:
    NRunSource(NFileReaderPtr file, std::vector<NDataRun> runs);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;

    // Reads a small file, such as a directory. Throws DAMAGED if it is larger than maxSize.
    [[nodiscard]] static QByteArray ReadAll(const NFileReaderPtr& file, const std::vector<NDataRun>& runs, quint64 maxSize);
    // Drops what comes after size. Throws DAMAGED if there is less.
    static void Cut(std::vector<NDataRun>& runs, quint64 size);

private:
    NFileReaderPtr file;
    std::vector<NDataRun> runs; // what is left to read
    size_t index = 0;
};

}
