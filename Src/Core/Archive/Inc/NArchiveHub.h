#pragma once

#include <QObject>
#include <QThreadPool>

#include "NArchiveFormat.h"
#include "NArchiveWriter.h"
#include "NExtractor.h"
#include "NPackRequest.h"

namespace NoAdZip
{

enum class NJobState
{
    IDLE,
    LISTING,
    EXTRACTING,
    PACKING
};

// Picks the format for a file, reads it on worker threads, and reports the result through signals.
// Only one job runs at a time. Requests made while busy are ignored.
class NArchiveHub final : public QObject
{
    Q_OBJECT
public:
    explicit NArchiveHub(QObject* parent = nullptr);
    ~NArchiveHub() override;

    void AddFormat(std::unique_ptr<NArchiveFormat> format);
    void AddWriter(std::unique_ptr<NArchiveWriter> writer);
    [[nodiscard]] QStringList GetSuffixes() const;
    // The extensions of archives that Pack can write
    [[nodiscard]] QStringList GetPackSuffixes() const;
    // The places in a new archive that the user can fill. Empty if the extension of the path is not known.
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& archivePath) const;
    [[nodiscard]] bool CanEncrypt(const QString& archivePath) const;
    [[nodiscard]] NJobState GetState() const;

    // The first format that knows the file, or nullptr
    [[nodiscard]] const NArchiveFormat* FindFormat(const NFileReader& file) const;
    struct NWriterChoice
    {
        const NArchiveWriter* writer = nullptr;
        QString suffix;
    };
    // The writer for the extension of the path
    [[nodiscard]] NWriterChoice FindWriter(const QString& archivePath) const;

    void OpenArchive(const QString& archivePath);
    void Extract(const QString& archivePath, const QString& targetDir);
    // Makes a new archive from files and folders.
    void Pack(const NoAdZip::NPackRequest& request);
    void Pack(const QStringList& paths, const QString& archivePath, NoAdZip::NPackLevel level, const QString& newPassword);
    void Cancel();
    // The password for the next job, if that is about this archive
    void SetPassword(const QString& archivePath, const QString& newPassword);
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
    struct NOpenArchive
    {
        QString path;
        NFileReaderPtr file;
        NArchiveReaderPtr reader;
    };
    using NOpenArchivePtr = std::shared_ptr<const NOpenArchive>;

    struct NOpenResult
    {
        NOpenArchivePtr archive;
        QString error;
        std::optional<NArchiveErrorKind> passwordProblem;
    };

    // These run on the worker thread. Open throws NArchiveError.
    [[nodiscard]] NOpenArchivePtr Open(const QString& archivePath, const QString& archivePassword, const NKeyRing& archiveKeys) const;
    [[nodiscard]] NExtractResult RunExtract(NOpenArchivePtr archive, const QString& archivePath, const QString& targetDir, const QString& archivePassword, const NKeyRing& archiveKeys);

    // Returns an error message, or an empty string.
    [[nodiscard]] QString RunPack(const NPackRequest& request);
    [[nodiscard]] NPackJob MakeJob(const NPackRequest& request, const NWriterChoice& choice) const;
    // Reports the progress if it has changed. Called from several threads.
    void ReportProgress(std::atomic_int& lastPercent, quint64 doneSize, quint64 totalSize);

    [[nodiscard]] bool StartJob(const QString& archivePath, NJobState newState);
    void SetState(NJobState newState);
    void OnListed(const NOpenResult& result);
    void ReportFailure(const QString& error, std::optional<NArchiveErrorKind> passwordProblem);
    void OnExtracted(const QString& targetDir, const NExtractResult& result);
    void OnPacked(const QString& archivePath, const QString& error);

    std::vector<std::unique_ptr<NArchiveFormat>> formats;
    std::vector<std::unique_ptr<NArchiveWriter>> writers;
    NOpenArchivePtr openArchive; // the last opened archive, so extracting does not have to read the list again
    QString password;            // for the archive in lastArchive
    NKeyRing keys;
    QString lastArchive;
    QString lastTargetDir; // empty if the last job was to open the archive
    NJobState state = NJobState::IDLE;
    std::atomic_bool isCancelRequested = false;
    QThreadPool workerPool;
};

}
