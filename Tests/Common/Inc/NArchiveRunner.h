#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include "NArchiveHub.h"

namespace NoAdZip
{

struct NRunResult
{
    bool isOk = false;
    bool isPasswordNeeded = false;
    bool isPasswordWrong = false;
    bool isCanceled = false;
    QString error;
    QList<NArchiveEntry> entries;
};

// Drives NArchiveHub the way the UI does, but waits for the result.
class NArchiveRunner final : public QObject
{
    Q_OBJECT
public:
    explicit NArchiveRunner(QObject* parent = nullptr);

    [[nodiscard]] NRunResult Open(const QString& archivePath, const QString& password = {});
    [[nodiscard]] NRunResult Extract(const QString& archivePath, const QString& targetDir, const QString& password = {});
    [[nodiscard]] NRunResult Pack(const QStringList& paths, const QString& archivePath, NPackLevel level = NPackLevel::NORMAL, const QString& password = {});
    // The next job is canceled as soon as it reports this progress.
    void CancelAt(int percent);
    [[nodiscard]] QStringList GetPackSuffixes() const;

private:
    // Waits until the job is over, and answers one question for a password.
    [[nodiscard]] NRunResult Wait(const QString& password);

    NArchiveHub* hub = nullptr;
    NRunResult result;
    std::optional<int> cancelPercent;
};

}
