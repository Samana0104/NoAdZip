#pragma once

#include <QList>

#include "NArchiveEntry.h"
#include "NArchiveError.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Receives the data of the entries.
class NEntrySink
{
public:
    NEntrySink() = default;
    virtual ~NEntrySink() = default;
    NEntrySink(const NEntrySink&) = delete;
    NEntrySink& operator=(const NEntrySink&) = delete;

    // May return without reading all data. Rethrows errors after which the source cannot be read any further.
    virtual void WriteEntry(qsizetype index, NByteSource& data) = 0;
};

// An open archive: its entries, and the data split into groups.
// The entries in one group are decoded one after another. Different groups are decoded on different threads.
class NArchiveReader
{
public:
    NArchiveReader() = default;
    virtual ~NArchiveReader() = default;
    NArchiveReader(const NArchiveReader&) = delete;
    NArchiveReader& operator=(const NArchiveReader&) = delete;

    [[nodiscard]] const QList<NArchiveEntry>& GetEntries() const;
    // Changes the paths of all entries, such as to put them into a folder.
    void RenameEntries(const std::function<QString(const QString& path)>& rename);

    [[nodiscard]] virtual size_t GetGroupCount() const = 0;
    // Memory needed to decode one group, for groups that need a lot. This limits the number of threads.
    [[nodiscard]] virtual quint64 GetGroupMemory() const;
    // Set if a damaged archive ends before its last entry.
    [[nodiscard]] virtual std::optional<NArchiveError> GetListError() const;
    // Throws ENCRYPTED or WRONG_PASSWORD if the data cannot be read with the password of the file.
    virtual void CheckPassword() const;
    // Passes every file with data to the sink. Directories and links are left out. Safe to call from several threads.
    // May throw NArchiveError.
    virtual void ReadGroup(size_t group, NEntrySink& sink) const = 0;

protected:
    QList<NArchiveEntry> entries;
};

using NArchiveReaderPtr = std::unique_ptr<NArchiveReader>;

}
