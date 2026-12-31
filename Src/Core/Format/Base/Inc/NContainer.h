#pragma once

#include "NFileReader.h"
#include "NKeptData.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Data that holds files one after another without packing them (tar, cpio).
// It is either a file itself, or packed as a whole, as in tar.gz.
class NContainer final
{
public:
    // The archive file from offset to its end
    explicit NContainer(NFileReaderPtr file, quint64 offset = 0);
    // Packed data. memory: what its decoders need, if it is a lot
    explicit NContainer(NPackedReader::NOpenStream open, quint64 memory = 0);

    // Opens the data at its start, to read the headers.
    [[nodiscard]] NSourcePtr Open() const;
    // Adds a file to the reader. Files that can be read on their own become separate groups.
    void AddFile(NPackedReader& reader, NArchiveEntry entry, NPackedFile file) const;
    // Call this when all headers were read without errors. If the unpacked data is still in memory, the reader uses it.
    void Finish(NPackedReader& reader) const;

private:
    NFileReaderPtr file; // nullptr for packed data
    quint64 fileOffset = 0;
    NPackedReader::NOpenStream open;
    quint64 memory = 0;
    NKeptDataPtr keptData; // what was read so far
};

}
