#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The journal of ext3 and ext4 (JBD2). A system that was not shut down cleanly leaves changes there, which are newer than the file system.
class NExtJournal final
{
public:
    NExtJournal() = delete;

    // Returns the file system as it is after replaying the journal. The file itself does not change.
    // journalBlocks: where each block of the journal is in the file system
    [[nodiscard]] static NFileReaderPtr Replay(const NFileReaderPtr& file, const std::vector<quint64>& journalBlocks, quint64 blockSize);
};

}
