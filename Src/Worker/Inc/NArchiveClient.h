#pragma once

#include <QObject>
#include <QProcess>

#include "NArchiveHub.h"
#include "NWorkerMessage.h"

namespace NoAdZip
{

// Opens, extracts and packs archives like NArchiveHub, but in another process with fewer rights (NArchiveWorker).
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
    // What can be packed, as in NArchiveHub
    [[nodiscard]] QStringList GetPackSuffixes() const;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& archivePath) const;
    [[nodiscard]] bool CanEncrypt(const QString& archivePath) const;
    [[nodiscard]] NJobState GetState() const;

    void OpenArchive(const QString& archivePath);
    void Extract(const QString& archivePath, const QString& targetDir);
    // Makes a new archive from files and folders.
    void Pack(const NoAdZip::NPackRequest& request);
    void Cancel();
    // Keys for games and consoles, for all jobs
    void SetKeys(const NKeyRing& newKeys);
    // Answers passwordNeeded: does the last job again with this password.
    void EnterPassword(const QString& newPassword);

signals:
    void stateChanged(NoAdZip::NJobState state);
    void archiveOpened(const QString& archivePath, const QList<NoAdZip::NArchiveEntry>& entries);
    void progressed(int percent);
    void extractFinished(const QString& targetDir);
    void packFinished(const QString& archivePath);
    void jobCanceled();
    // The archive needs a password. isWrong: the last one did not work.
    void passwordNeeded(const QString& archivePath, bool isWrong);
    void failed(const QString& error);

private:
    void StartJob(const QString& archivePath, const QString& targetDir);
    void StartWorker(const NWorkerRequest& request, NJobState newState);
    void ReadMessages();
    // Everything from a worker is checked, because a hostile archive may have taken it over. False if it makes no sense.
    [[nodiscard]] bool HandleMessage(const QByteArray& message);
    // The worker ended without a result, or sent nonsense.
    void OnWorkerLost();
    void ReportFinished();
    // Lets go of the worker and reports the result.
    void FinishJob(const std::function<void()>& report);
    void SetState(NJobState newState);

    QString program;
    NArchiveHub hub;            // Only tells what it can do. The workers do the jobs.
    QProcess* worker = nullptr; // a child object
    QByteArray received;
    qint64 receivedSize = 0; // of all messages of the job
    QList<NArchiveEntry> entries;
    QString lastArchive;
    QString lastTargetDir; // empty if the last job was to open the archive
    QString password;      // for the archive in lastArchive
    NKeyRing keys;
    QString packedArchive; // what the last Pack makes
    NJobState state = NJobState::IDLE;
    bool isCancelRequested = false;
};

}
