#pragma once

#include <QObject>
#include <QProcess>

#include "NArchiveHub.h"
#include "NWorkerMessage.h"

namespace NoAdZip
{

// Opens and extracts archives like NArchiveHub, but in another process with fewer rights (NArchiveWorker).
// If a damaged or hostile archive brings that process down, the app only shows an error.
// Only one job runs at a time. Requests made while busy are ignored.
class NArchiveClient final : public QObject
{
    Q_OBJECT
public:
    // program: the executable of this app
    explicit NArchiveClient(const QString& program, QObject* parent = nullptr);
    ~NArchiveClient() override;

    [[nodiscard]] QStringList GetSuffixes() const;
    [[nodiscard]] NJobState GetState() const;

    void OpenArchive(const QString& archivePath);
    void Extract(const QString& archivePath, const QString& targetDir);
    void Cancel();
    // Answers passwordNeeded: does the last job again with this password.
    void EnterPassword(const QString& newPassword);

signals:
    void stateChanged(NoAdZip::NJobState state);
    void archiveOpened(const QString& archivePath, const QList<NoAdZip::NArchiveEntry>& entries);
    void progressed(int percent);
    void extractFinished(const QString& targetDir);
    void jobCanceled();
    // The archive needs a password. isWrong: the last one did not work.
    void passwordNeeded(const QString& archivePath, bool isWrong);
    void failed(const QString& error);

private:
    void StartJob(const QString& archivePath, const QString& targetDir);
    void ReadMessages();
    // Everything from a worker is checked, because a hostile archive may have taken it over. False if it makes no sense.
    [[nodiscard]] bool HandleMessage(const QByteArray& message);
    // The worker ended without a result, or sent nonsense.
    void OnWorkerLost();
    // Lets go of the worker and reports the result.
    void FinishJob(const std::function<void()>& report);
    void SetState(NJobState newState);

    QString program;
    QStringList suffixes;
    QProcess* worker = nullptr; // a child object
    QByteArray received;
    qint64 receivedSize = 0; // of all messages of the job
    QList<NArchiveEntry> entries;
    QString lastArchive;
    QString lastTargetDir; // empty if the last job was to open the archive
    QString password;      // for the archive in lastArchive
    NJobState state = NJobState::IDLE;
    bool isCancelRequested = false;
};

}
