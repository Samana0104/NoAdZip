#include "NArchiveHub.h"

#include <QDir>
#include <QFileInfo>

#include "NDataManager.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_PERCENT = 100;

int ToPercent(qint64 doneBytes, qint64 totalBytes)
{
    int percent = 0;
    if(totalBytes > 0)
    {
        const double ratio = static_cast<double>(doneBytes) / static_cast<double>(totalBytes);
        percent = qBound(0, static_cast<int>(ratio * MAX_PERCENT), MAX_PERCENT);
    }
    return percent;
}

}

NArchiveHub::NArchiveHub(QObject* parent)
    : QObject(parent)
{
    this->workerPool.setMaxThreadCount(1);
}

NArchiveHub::~NArchiveHub()
{
    // The worker thread uses backends and this, so wait for it before they are destroyed.
    Cancel();
    this->workerPool.waitForDone();
}

void NArchiveHub::AddBackend(std::unique_ptr<NArchiveBackend> backend)
{
    this->backends.push_back(std::move(backend));
}

QStringList NArchiveHub::GetSuffixes() const
{
    QStringList suffixes;
    for(const auto& backend : this->backends)
    {
        suffixes << backend->GetSuffixes();
    }
    suffixes.removeDuplicates();
    return suffixes;
}

NJobState NArchiveHub::GetState() const
{
    return this->state;
}

void NArchiveHub::OpenArchive(const QString& archivePath)
{
    if(this->state != NJobState::IDLE)
    {
        return;
    }
    const NArchiveBackend* backend = FindBackend(archivePath);
    if(!backend)
    {
        return;
    }

    SetState(NJobState::LISTING);
    this->workerPool.start([this, backend, archivePath]
                           {
                               const NListResult result = backend->List(archivePath);
                               QMetaObject::invokeMethod(
                                   this, [this, archivePath, result]
                                   {
                                       OnListed(archivePath, result);
                                   },
                                   Qt::QueuedConnection);
                           });
}

void NArchiveHub::Extract(const QString& archivePath, const QString& targetDir)
{
    if(this->state != NJobState::IDLE)
    {
        return;
    }
    const NArchiveBackend* backend = FindBackend(archivePath);
    if(!backend)
    {
        return;
    }

    this->isCancelRequested = false;
    SetState(NJobState::EXTRACTING);
    this->workerPool.start([this, backend, archivePath, targetDir]
                           {
                               int lastPercent = -1;
                               const NProgressCallback onProgress = [this, &lastPercent](qint64 doneBytes, qint64 totalBytes)
                               {
                                   // Report only when the value changes, so events do not pile up in the UI.
                                   const int percent = ToPercent(doneBytes, totalBytes);
                                   if(percent != lastPercent)
                                   {
                                       lastPercent = percent;
                                       QMetaObject::invokeMethod(
                                           this, [this, percent]
                                           {
                                               emit extractProgressed(percent);
                                           },
                                           Qt::QueuedConnection);
                                   }
                                   return !this->isCancelRequested;
                               };
                               const NExtractResult result = backend->Extract(archivePath, targetDir, onProgress);
                               QMetaObject::invokeMethod(
                                   this, [this, targetDir, result]
                                   {
                                       OnExtracted(targetDir, result);
                                   },
                                   Qt::QueuedConnection);
                           });
}

void NArchiveHub::Cancel()
{
    this->isCancelRequested = true;
}

const NArchiveBackend* NArchiveHub::FindBackend(const QString& archivePath)
{
    const QFileInfo file(archivePath);
    if(!file.isFile())
    {
        emit failed(Text("error.notFound", QDir::toNativeSeparators(archivePath)));
        return nullptr;
    }
    for(const auto& backend : this->backends)
    {
        for(const QString& suffix : backend->GetSuffixes())
        {
            if(file.fileName().endsWith(QLatin1Char('.') + suffix, Qt::CaseInsensitive))
            {
                return backend.get();
            }
        }
    }
    emit failed(Text("error.unsupported", file.fileName()));
    return nullptr;
}

void NArchiveHub::SetState(NJobState newState)
{
    this->state = newState;
    emit stateChanged(newState);
}

void NArchiveHub::OnListed(const QString& archivePath, const NListResult& result)
{
    SetState(NJobState::IDLE);
    if(result.isOk)
    {
        emit archiveOpened(archivePath, result.entries);
    }
    else
    {
        emit failed(result.error);
    }
}

void NArchiveHub::OnExtracted(const QString& targetDir, const NExtractResult& result)
{
    SetState(NJobState::IDLE);
    if(result.isOk)
    {
        emit extractFinished(targetDir);
    }
    else if(this->isCancelRequested)
    {
        emit extractCanceled();
    }
    else
    {
        emit failed(result.error);
    }
}

}
