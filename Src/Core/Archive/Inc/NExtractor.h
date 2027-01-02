#pragma once

#include <QFile>
#include <QHash>
#include <QSet>
#include <QString>

#include "NArchiveError.h"
#include "NArchiveReader.h"

namespace NoAdZip
{

struct NExtractResult
{
    bool isOk = false;
    QString error;
    std::optional<NArchiveErrorKind> passwordProblem; // ENCRYPTED or WRONG_PASSWORD if nothing was extracted because of it
};

// Called often, from several threads. Returns false when the user has canceled.
using NProgressCallback = std::function<bool()>;

// Writes the entries of an archive to a folder, on several threads.
// All checks on paths are here, so formats do not have to care about hostile names.
class NExtractor final : public NEntrySink
{
public:
    NExtractor(const NArchiveReader& reader, const QString& targetDir, NProgressCallback onProgress);

    // Never replaces files that exist: the new file gets another name.
    // If some entries fail, the others are still extracted, and the result tells how many are missing.
    [[nodiscard]] NExtractResult Run();

    void WriteEntry(qsizetype index, NByteSource& data) override;

private:
    // The groups that a thread has taken but not started.
    struct NGroupRange
    {
        size_t next = 0;
        size_t end = 0;
    };

    [[nodiscard]] size_t GetThreadCount() const;
    void RunGroups(size_t thread);
    // Returns the next group for a thread, or nothing if all are taken.
    // Threads take neighbors together: files in one folder can only be made one after another, so each thread should have its own.
    [[nodiscard]] std::optional<size_t> TakeGroup(size_t thread);
    void CreateDirectories();
    void CreateLinks();
    void CreateLink(const NArchiveEntry& entry, const QString& target);
    // Keeps the target of a link that is stored as data. The link itself is made later.
    void ReadLinkTarget(qsizetype index, NByteSource& data);

    // Returns the absolute path for an entry and creates its parent folder.
    [[nodiscard]] QString PreparePath(const QString& entryPath);
    // Creates a file that does not exist yet, under another name if necessary.
    void OpenNewFile(QFile& file, const QString& path);
    // Returns false if another entry has the name already.
    [[nodiscard]] bool ReserveName(const QString& path);
    void MakeDirectory(const QString& relativeDir);
    void ReportError(const NArchiveError& error);
    [[nodiscard]] NExtractResult MakeResult() const;

    const NArchiveReader& reader;
    QString targetDir; // canonical path
    NProgressCallback onProgress;
    std::atomic_bool isAborted = false; // no sense in trying the other entries
    std::vector<quint8> isDone;         // one flag for each entry, set by the thread that handles it

    std::mutex groupMutex; // guards the next two
    size_t nextGroup = 0;
    std::vector<NGroupRange> ranges; // by thread

    std::mutex mutex; // guards everything below
    std::optional<NArchiveError> firstError;
    QSet<QString> madeDirs;
    QSet<QString> usedNames;
    QHash<qsizetype, QString> linkTargets; // by entry, for links that are stored as data
    QHash<QString, QString> writtenFiles;  // path in the archive → path on disk, only if there are hard links
    bool hasHardLinks = false;
};

}
