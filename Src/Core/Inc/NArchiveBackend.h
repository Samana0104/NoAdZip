#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include "NArchiveEntry.h"

namespace NoAdZip
{

struct NListResult
{
    bool isOk = false;
    QList<NArchiveEntry> entries;
    QString error; // reason for the failure, shown to the user as is
};

struct NExtractResult
{
    bool isOk = false;
    QString error;
};

// Reports progress. Returns false when the user has canceled: stop right away and finish with isOk = false.
using NProgressCallback = std::function<bool(qint64 doneBytes, qint64 totalBytes)>;

// Adapter for an archive library. To add a format, implement this and register it in NApplication::RegisterBackends.
//
// List and Extract are called on a worker thread. They may block, but must not touch the UI or throw exceptions.
class NArchiveBackend
{
public:
    NArchiveBackend() = default;
    virtual ~NArchiveBackend() = default;
    NArchiveBackend(const NArchiveBackend&) = delete;
    NArchiveBackend& operator=(const NArchiveBackend&) = delete;

    // Lowercase extensions without the dot: "zip", "7z", "tar.gz"
    [[nodiscard]] virtual QStringList GetSuffixes() const = 0;
    [[nodiscard]] virtual NListResult List(const QString& archivePath) const = 0;
    // Do not trust entry paths. Entries that would write outside targetDir ("../" or absolute paths) must not be extracted.
    [[nodiscard]] virtual NExtractResult Extract(const QString& archivePath, const QString& targetDir,
                                                 const NProgressCallback& onProgress) const = 0;
};

}
