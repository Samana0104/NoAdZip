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

// 파일에 맞는 백엔드를 골라 작업 스레드에서 실행하고, 결과를 시그널로 알린다.
// 작업은 한 번에 하나만 한다. 작업 중에 들어온 요청은 무시한다.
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
    void Cancel(); // 압축 풀기만 취소할 수 있다

signals:
    void stateChanged(NoAdZip::NJobState state);
    void archiveOpened(const QString& archivePath, const QList<NoAdZip::NArchiveEntry>& entries);
    void extractProgressed(int percent);
    void extractFinished(const QString& targetDir);
    void extractCanceled();
    void failed(const QString& error);

private:
    // 쓸 수 없는 파일이면 failed 를 내보내고 nullptr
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
