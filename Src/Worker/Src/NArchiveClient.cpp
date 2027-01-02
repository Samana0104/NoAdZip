#include "NArchiveClient.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <QtEndian>

#include "NArchiveWorker.h"
#include "NDataManager.h"
#include "NFormatRegistry.h"

namespace NoAdZip
{

namespace
{

constexpr std::chrono::milliseconds MAX_END_TIME{ 10000 }; // for a worker that was told to stop
constexpr qint64 MAX_RECEIVED_SIZE = 1024LL * 1024 * 1024; // the list of a few million entries

}

NArchiveClient::NArchiveClient(const QString& program, QObject* parent)
    : QObject(parent)
    , program(program)
{
    NFormatRegistry::Register(this->hub);
}

NArchiveClient::~NArchiveClient()
{
    // Gives the worker the time to remove the file that is only half written.
    if(this->worker)
    {
        this->worker->disconnect(this);
        this->worker->closeWriteChannel();
        if(!this->worker->waitForFinished(static_cast<int>(MAX_END_TIME.count())))
        {
            this->worker->kill();
        }
    }
}

QStringList NArchiveClient::GetSuffixes() const
{
    const QStringList suffixes = this->hub.GetSuffixes();
    return suffixes;
}

QStringList NArchiveClient::GetPackSuffixes() const
{
    const QStringList suffixes = this->hub.GetPackSuffixes();
    return suffixes;
}

QList<NPackSlot> NArchiveClient::GetSlots(const QString& archivePath) const
{
    const QList<NPackSlot> places = this->hub.GetSlots(archivePath);
    return places;
}

bool NArchiveClient::CanEncrypt(const QString& archivePath) const
{
    const bool canEncrypt = this->hub.CanEncrypt(archivePath);
    return canEncrypt;
}

NJobState NArchiveClient::GetState() const
{
    return this->state;
}

void NArchiveClient::OpenArchive(const QString& archivePath)
{
    StartJob(archivePath, {});
}

void NArchiveClient::Extract(const QString& archivePath, const QString& targetDir)
{
    StartJob(archivePath, targetDir);
}

void NArchiveClient::Pack(const NPackRequest& request)
{
    if(this->state != NJobState::IDLE)
    {
        return;
    }
    // Absolute paths, because the worker may not have the same current folder.
    const auto toAbsolute = [](const QStringList& paths)
    {
        QStringList absolutePaths;
        for(const QString& path : paths)
        {
            absolutePaths.push_back(QFileInfo(path).absoluteFilePath());
        }
        return absolutePaths;
    };
    NPackRequest pack = request;
    pack.archivePath = QFileInfo(request.archivePath).absoluteFilePath();
    pack.paths = toAbsolute(request.paths);
    for(QStringList& paths : pack.slotPaths)
    {
        paths = toAbsolute(paths);
    }
    this->packedArchive = request.archivePath;
    NWorkerRequest workerRequest;
    workerRequest.language = NDataManager::GetInstance().GetLanguage();
    workerRequest.pack = std::move(pack);
    StartWorker(workerRequest, NJobState::PACKING);
}

void NArchiveClient::SetKeys(const NKeyRing& newKeys)
{
    this->keys = newKeys;
}

void NArchiveClient::EnterPassword(const QString& newPassword)
{
    if(this->state != NJobState::IDLE || this->lastArchive.isEmpty())
    {
        return;
    }
    this->password = newPassword;
    // Copies, because the job changes the members.
    const QString archivePath = this->lastArchive;
    const QString targetDir = this->lastTargetDir;
    StartJob(archivePath, targetDir);
}

void NArchiveClient::Cancel()
{
    if(!this->worker || this->isCancelRequested)
    {
        return;
    }
    this->isCancelRequested = true;
    this->worker->write(&NWorkerMessage::CANCEL_BYTE, 1);
    QTimer::singleShot(MAX_END_TIME, this->worker, &QProcess::kill);
}

void NArchiveClient::StartJob(const QString& archivePath, const QString& targetDir)
{
    if(this->state != NJobState::IDLE)
    {
        return;
    }
    if(!QFileInfo(archivePath).isFile())
    {
        emit failed(Text("error.notFound", QDir::toNativeSeparators(archivePath)));
        return;
    }
    if(this->lastArchive != archivePath)
    {
        this->lastArchive = archivePath;
        this->password.clear();
    }
    this->lastTargetDir = targetDir;
    // Absolute paths, because the worker may not have the same current folder.
    const NWorkerRequest request{ QFileInfo(archivePath).absoluteFilePath(), targetDir.isEmpty() ? QString() : QFileInfo(targetDir).absoluteFilePath(), this->password,
                                  NDataManager::GetInstance().GetLanguage(), this->keys.ToText(), std::nullopt };
    StartWorker(request, targetDir.isEmpty() ? NJobState::LISTING : NJobState::EXTRACTING);
}

void NArchiveClient::StartWorker(const NWorkerRequest& request, NJobState newState)
{
    this->isCancelRequested = false;
    this->received.clear();
    this->receivedSize = 0;
    this->entries.clear();

    this->worker = new QProcess(this);
    this->worker->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(this->worker, &QProcess::readyReadStandardOutput, this, &NArchiveClient::ReadMessages);
    connect(this->worker, &QProcess::finished, this, &NArchiveClient::OnWorkerLost);
    connect(this->worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error)
            {
                // After the other errors comes finished.
                if(error == QProcess::FailedToStart)
                {
                    OnWorkerLost();
                }
            },
            Qt::QueuedConnection);
    SetState(newState);
    this->worker->start(this->program, { QString::fromLatin1(NArchiveWorker::ARGUMENT) });
    this->worker->write(NWorkerMessage::PackRequest(request));
}

void NArchiveClient::ReadMessages()
{
    const QByteArray data = this->worker->readAllStandardOutput();
    this->received += data;
    this->receivedSize += data.size();
    qsizetype pos = 0;
    while(this->worker && this->received.size() - pos >= static_cast<qsizetype>(sizeof(quint32)))
    {
        const quint32 size = qFromLittleEndian<quint32>(this->received.constData() + pos);
        if(size > NWorkerMessage::MAX_SIZE || this->receivedSize > MAX_RECEIVED_SIZE)
        {
            OnWorkerLost();
            return;
        }
        const qsizetype start = pos + static_cast<qsizetype>(sizeof(quint32));
        if(this->received.size() - start < static_cast<qsizetype>(size))
        {
            break;
        }
        pos = start + static_cast<qsizetype>(size);
        if(!HandleMessage(this->received.sliced(start, size)))
        {
            OnWorkerLost();
            return;
        }
    }
    if(this->worker)
    {
        this->received.remove(0, pos);
    }
}

bool NArchiveClient::HandleMessage(const QByteArray& message)
{
    QDataStream stream(message);
    stream.setVersion(NWorkerMessage::STREAM_VERSION);
    quint8 kind = 0;
    stream >> kind;
    bool isValid = stream.status() == QDataStream::Ok;
    if(!isValid)
    {
        return false;
    }
    switch(static_cast<NWorkerMessageKind>(kind))
    {
    case NWorkerMessageKind::ENTRIES:
        isValid = this->state == NJobState::LISTING && NWorkerMessage::ReadEntries(stream, this->entries);
        break;
    case NWorkerMessageKind::PROGRESS:
    {
        qint32 percent = 0;
        stream >> percent;
        isValid = stream.status() == QDataStream::Ok && percent >= 0 && percent <= 100;
        if(isValid)
        {
            emit progressed(percent);
        }
        break;
    }
    case NWorkerMessageKind::FINISHED:
        ReportFinished();
        break;
    case NWorkerMessageKind::CANCELED:
        isValid = this->isCancelRequested;
        if(isValid)
        {
            FinishJob([this]
                      {
                          emit jobCanceled();
                      });
        }
        break;
    case NWorkerMessageKind::PASSWORD_NEEDED:
    {
        bool isWrong = false;
        stream >> isWrong;
        isValid = stream.status() == QDataStream::Ok && this->state != NJobState::PACKING;
        if(isValid)
        {
            FinishJob([this, isWrong]
                      {
                          emit passwordNeeded(this->lastArchive, isWrong);
                      });
        }
        break;
    }
    case NWorkerMessageKind::FAILED:
    {
        QString error;
        stream >> error;
        isValid = stream.status() == QDataStream::Ok;
        if(isValid)
        {
            FinishJob([this, &error]
                      {
                          emit failed(error);
                      });
        }
        break;
    }
    default:
        isValid = false;
        break;
    }
    return isValid;
}

void NArchiveClient::ReportFinished()
{
    FinishJob([this, finishedState = this->state]
              {
                  switch(finishedState)
                  {
                  case NJobState::LISTING:
                      emit archiveOpened(this->lastArchive, this->entries);
                      break;
                  case NJobState::PACKING:
                      emit packFinished(this->packedArchive);
                      break;
                  default:
                      emit extractFinished(this->lastTargetDir);
                      break;
                  }
              });
}

void NArchiveClient::OnWorkerLost()
{
    if(!this->worker)
    {
        return;
    }
    this->worker->kill();
    const char* error = "error.workerLost";
    if(this->state == NJobState::EXTRACTING)
    {
        error = "error.workerLostExtracting";
    }
    else if(this->state == NJobState::PACKING)
    {
        error = "error.workerLostPacking";
    }
    FinishJob([this, error]
              {
                  if(this->isCancelRequested)
                  {
                      emit jobCanceled();
                  }
                  else
                  {
                      emit failed(Text(error));
                  }
              });
}

void NArchiveClient::FinishJob(const std::function<void()>& report)
{
    QProcess* process = std::exchange(this->worker, nullptr);
    process->disconnect(this);
    if(process->state() == QProcess::NotRunning)
    {
        process->deleteLater();
    }
    else
    {
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        process->closeWriteChannel(); // the worker ends when it sees this
        QTimer::singleShot(MAX_END_TIME, process, &QProcess::kill);
    }
    this->received.clear();
    SetState(NJobState::IDLE);
    report();
}

void NArchiveClient::SetState(NJobState newState)
{
    this->state = newState;
    emit stateChanged(newState);
}

}
