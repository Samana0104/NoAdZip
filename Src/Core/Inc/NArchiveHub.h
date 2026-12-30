#pragma once

#include <QObject>
#include <QThreadPool>

#include "NArchiveBackend.h"

namespace NoAdZip
{

enum class NJobState
{
    IDLE,
    LISTING,
    EXTRACTING
};

// Picks the backend for a file, runs it on a worker thread, and reports the result through signals.
// Only one job runs at a time. Requests made while busy are ignored.
class NArchiveHub final : public QObject
{
    Q_OBJECT
public:
    explicit NArchiveHub(QObject* parent = nullptr);
    ~NArchiveHub() override;

    void AddBackend(std::unique_ptr<NArchiveBackend> backend);
    [[nodiscard]] QStringList GetSuffixes() const;
    [[nodiscard]] NJobState GetState() const;

    void OpenArchive(const QString& archivePath);
    void Extract(const QString& archivePath, const QString& targetDir);
    void Cancel(); // only extraction can be canceled

signals:
    void stateChanged(NoAdZip::NJobState state);
    void archiveOpened(const QString& archivePath, const QList<NoAdZip::NArchiveEntry>& entries);
    void extractProgressed(int percent);
    void extractFinished(const QString& targetDir);
    void extractCanceled();
    void failed(const QString& error);

private:
    // Emits failed and returns nullptr if the file cannot be used
    [[nodiscard]] const NArchiveBackend* FindBackend(const QString& archivePath);
    void SetState(NJobState newState);
    void OnListed(const QString& archivePath, const NListResult& result);
    void OnExtracted(const QString& targetDir, const NExtractResult& result);

    std::vector<std::unique_ptr<NArchiveBackend>> backends;
    NJobState state = NJobState::IDLE;
    std::atomic_bool isCancelRequested = false;
    QThreadPool workerPool;
};

}
