#include "NArchiveHub.h"

#include <QDir>
#include <QFileInfo>

#include "NDataManager.h"
#include "NPackCollector.h"
#include "NSlotFiller.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_PERCENT = 100;

int ToPercent(quint64 doneBytes, quint64 totalBytes)
{
    int percent = 0;
    if(totalBytes > 0)
    {
        const double ratio = static_cast<double>(doneBytes) / static_cast<double>(totalBytes);
        percent = qBound(0, static_cast<int>(ratio * MAX_PERCENT), MAX_PERCENT);
    }
    return percent;
}

std::optional<NArchiveErrorKind> GetPasswordProblem(const NArchiveError& error)
{
    const NArchiveErrorKind kind = error.GetKind();
    std::optional<NArchiveErrorKind> problem;
    if(kind == NArchiveErrorKind::ENCRYPTED || kind == NArchiveErrorKind::WRONG_PASSWORD)
    {
        problem = kind;
    }
    else if((kind == NArchiveErrorKind::KEY_NEEDED || kind == NArchiveErrorKind::WRONG_KEY) && !error.GetDetail().contains(QLatin1Char('/')))
    {
        // A single key can be entered like a password.
        problem = kind == NArchiveErrorKind::KEY_NEEDED ? NArchiveErrorKind::ENCRYPTED : NArchiveErrorKind::WRONG_PASSWORD;
    }
    return problem;
}

}

NArchiveHub::NArchiveHub(QObject* parent)
    : QObject(parent)
{
    this->workerPool.setMaxThreadCount(1);
}

NArchiveHub::~NArchiveHub()
{
    // The worker thread uses formats and this, so wait for it before they are destroyed.
    Cancel();
    this->workerPool.waitForDone();
}

void NArchiveHub::AddFormat(std::unique_ptr<NArchiveFormat> format)
{
    this->formats.push_back(std::move(format));
}

QStringList NArchiveHub::GetSuffixes() const
{
    QStringList suffixes;
    for(const auto& format : this->formats)
    {
        suffixes << format->GetSuffixes();
    }
    suffixes.removeDuplicates();
    return suffixes;
}

void NArchiveHub::AddWriter(std::unique_ptr<NArchiveWriter> writer)
{
    this->writers.push_back(std::move(writer));
}

QStringList NArchiveHub::GetPackSuffixes() const
{
    QStringList suffixes;
    for(const auto& writer : this->writers)
    {
        suffixes << writer->GetSuffixes();
    }
    return suffixes;
}

QList<NPackSlot> NArchiveHub::GetSlots(const QString& archivePath) const
{
    const NWriterChoice choice = FindWriter(archivePath);
    const QList<NPackSlot> places = choice.writer ? choice.writer->GetSlots(choice.suffix) : QList<NPackSlot>();
    return places;
}

bool NArchiveHub::CanEncrypt(const QString& archivePath) const
{
    const NWriterChoice choice = FindWriter(archivePath);
    return choice.writer && choice.writer->CanEncrypt();
}

NJobState NArchiveHub::GetState() const
{
    return this->state;
}

void NArchiveHub::OpenArchive(const QString& archivePath)
{
    if(!StartJob(archivePath, NJobState::LISTING))
    {
        return;
    }
    this->openArchive.reset();
    this->lastTargetDir.clear();
    this->workerPool.start([this, archivePath, archivePassword = this->password, archiveKeys = this->keys]
                           {
                               NOpenResult result;
                               try
                               {
                                   result.archive = Open(archivePath, archivePassword, archiveKeys);
                               }
                               catch(const NArchiveError& error)
                               {
                                   result.error = error.GetMessageText();
                                   result.passwordProblem = GetPasswordProblem(error);
                               }
                               catch(const std::exception&)
                               {
                                   result.error = NArchiveError(NArchiveErrorKind::TOO_LARGE).GetMessageText(); // out of memory
                               }
                               QMetaObject::invokeMethod(
                                   this, [this, result]
                                   {
                                       OnListed(result);
                                   },
                                   Qt::QueuedConnection);
                           });
}

void NArchiveHub::Extract(const QString& archivePath, const QString& targetDir)
{
    if(!StartJob(archivePath, NJobState::EXTRACTING))
    {
        return;
    }
    this->lastTargetDir = targetDir;
    this->workerPool.start([this, archive = this->openArchive, archivePath, targetDir, archivePassword = this->password, archiveKeys = this->keys]
                           {
                               const NExtractResult result = RunExtract(archive, archivePath, targetDir, archivePassword, archiveKeys);
                               QMetaObject::invokeMethod(
                                   this, [this, targetDir, result]
                                   {
                                       OnExtracted(targetDir, result);
                                   },
                                   Qt::QueuedConnection);
                           });
}

void NArchiveHub::Pack(const QStringList& paths, const QString& archivePath, NPackLevel level, const QString& newPassword)
{
    Pack(NPackRequest{ archivePath, paths, {}, {}, level, newPassword });
}

void NArchiveHub::Pack(const NPackRequest& request)
{
    if(this->state != NJobState::IDLE)
    {
        return;
    }
    this->isCancelRequested = false;
    this->openArchive.reset(); // it may be the file that is replaced
    SetState(NJobState::PACKING);
    this->workerPool.start([this, request]
                           {
                               const QString error = RunPack(request);
                               QMetaObject::invokeMethod(
                                   this, [this, archivePath = request.archivePath, error]
                                   {
                                       OnPacked(archivePath, error);
                                   },
                                   Qt::QueuedConnection);
                           });
}

void NArchiveHub::SetPassword(const QString& archivePath, const QString& newPassword)
{
    this->lastArchive = archivePath;
    this->password = newPassword;
}

void NArchiveHub::SetKeys(const NKeyRing& newKeys)
{
    this->keys = newKeys;
}

void NArchiveHub::EnterPassword(const QString& newPassword)
{
    if(this->state != NJobState::IDLE || this->lastArchive.isEmpty())
    {
        return;
    }
    this->password = newPassword;
    // Copies, because the jobs change the members.
    const QString archivePath = this->lastArchive;
    const QString targetDir = this->lastTargetDir;
    if(targetDir.isEmpty())
    {
        OpenArchive(archivePath);
    }
    else
    {
        Extract(archivePath, targetDir);
    }
}

void NArchiveHub::Cancel()
{
    this->isCancelRequested = true;
}

NArchiveHub::NOpenArchivePtr NArchiveHub::Open(const QString& archivePath, const QString& archivePassword, const NKeyRing& archiveKeys) const
{
    auto archive = std::make_shared<NOpenArchive>();
    archive->path = archivePath;
    archive->file = std::make_shared<NFileReader>(archivePath, &this->isCancelRequested);
    archive->file->SetPassword(archivePassword);
    archive->file->SetKeys(archiveKeys);
    const NArchiveFormat* format = FindFormat(*archive->file);
    if(!format)
    {
        throw NArchiveError(NArchiveErrorKind::UNKNOWN_FORMAT, QFileInfo(archivePath).fileName());
    }
    archive->reader = format->Open(archive->file);
    archive->file->Release();
    return archive;
}

const NArchiveFormat* NArchiveHub::FindFormat(const NFileReader& file) const
{
    for(const auto& format : this->formats)
    {
        if(format->IsMatch(file))
        {
            return format.get();
        }
    }
    return nullptr;
}

NExtractResult NArchiveHub::RunExtract(NOpenArchivePtr archive, const QString& archivePath, const QString& targetDir,
                                       const QString& archivePassword, const NKeyRing& archiveKeys)
{
    NExtractResult result;
    try
    {
        if(!archive || archive->path != archivePath)
        {
            archive = Open(archivePath, archivePassword, archiveKeys);
        }
        archive->file->SetPassword(archivePassword);
        // Ask before any file is written, so that trying again does not write files twice.
        archive->reader->CheckPassword();
        const NFileReader& file = *archive->file;
        file.ResetReadBytes();
        // The size of the output is often unknown, so the progress is how much of the archive was read.
        std::atomic_int lastPercent = -1;
        const NProgressCallback onProgress = [this, &file, &lastPercent]
        {
            ReportProgress(lastPercent, file.GetReadBytes(), file.GetSize());
            return !this->isCancelRequested;
        };
        NExtractor extractor(*archive->reader, targetDir, onProgress);
        result = extractor.Run();
        file.Release();
    }
    catch(const NArchiveError& error)
    {
        result.error = error.GetMessageText();
        result.passwordProblem = GetPasswordProblem(error);
    }
    catch(const std::exception&)
    {
        result.error = NArchiveError(NArchiveErrorKind::TOO_LARGE).GetMessageText(); // out of memory
    }
    return result;
}

void NArchiveHub::ReportProgress(std::atomic_int& lastPercent, quint64 doneSize, quint64 totalSize)
{
    const int percent = ToPercent(doneSize, totalSize);
    int previous = lastPercent;
    // Report only when the value grows, so events do not pile up in the UI.
    while(percent > previous)
    {
        if(lastPercent.compare_exchange_weak(previous, percent))
        {
            QMetaObject::invokeMethod(
                this, [this, percent]
                {
                    emit progressed(percent);
                },
                Qt::QueuedConnection);
            break;
        }
    }
}

NArchiveHub::NWriterChoice NArchiveHub::FindWriter(const QString& archivePath) const
{
    // The longest extension wins: "tar.gz" before "gz".
    const QString name = QFileInfo(archivePath).fileName().toLower();
    NWriterChoice choice;
    for(const auto& writer : this->writers)
    {
        const QStringList suffixes = writer->GetSuffixes();
        for(const QString& suffix : suffixes)
        {
            if(suffix.size() > choice.suffix.size() && name.endsWith(QLatin1Char('.') + suffix))
            {
                choice = { writer.get(), suffix };
            }
        }
    }
    return choice;
}

NPackJob NArchiveHub::MakeJob(const NPackRequest& request, const NWriterChoice& choice) const
{
    const QList<NPackSlot> places = choice.writer->GetSlots(choice.suffix);
    const bool isRoot = choice.writer->IsFolderRoot(choice.suffix);
    NPackJob job;
    job.suffix = choice.suffix;
    job.level = request.level;
    job.password = request.password;
    for(const NPackSlot& place : places)
    {
        if(!place.IsForFiles())
        {
            job.values.insert(place.key, request.values.value(place.key, place.value));
            continue;
        }
        QList<NPackItem> items = NPackCollector::Collect(request.slotPaths.value(place.key), isRoot, request.archivePath, this->isCancelRequested);
        for(NPackItem& item : items)
        {
            item.slot = place.key;
        }
        job.items << items;
    }
    job.items << NPackCollector::Collect(request.paths, isRoot, request.archivePath, this->isCancelRequested);
    const QStringList left = NSlotFiller::Fill(places, job.items);
    if(!left.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::NO_SLOT, left.first());
    }
    NSlotFiller::CheckRequired(places, job);
    return job;
}

QString NArchiveHub::RunPack(const NPackRequest& request)
{
    QString error;
    try
    {
        const NWriterChoice choice = FindWriter(request.archivePath);
        if(!choice.writer)
        {
            throw NArchiveError(NArchiveErrorKind::UNKNOWN_FORMAT, QFileInfo(request.archivePath).fileName());
        }
        if(!request.password.isEmpty() && !choice.writer->CanEncrypt())
        {
            ThrowUnsupported(QFileInfo(request.archivePath).fileName());
        }
        const NPackJob job = MakeJob(request, choice);
        const bool isSingleFile = job.items.size() == 1 && !job.items.first().isDirectory && !job.items.first().IsLink();
        if(!choice.writer->CanPackMany() && !isSingleFile)
        {
            throw NArchiveError(NArchiveErrorKind::NEEDS_CONTAINER, choice.suffix);
        }

        quint64 totalSize = 0;
        for(const NPackItem& item : job.items)
        {
            totalSize += NPackInput::GetSize(item);
        }
        std::atomic<quint64> doneSize = 0;
        std::atomic_int lastPercent = -1;
        const NPackMonitor monitor([&](quint64 packedSize)
                                   {
                                       doneSize += packedSize;
                                       ReportProgress(lastPercent, doneSize, totalSize);
                                       return !this->isCancelRequested;
                                   });
        const NPackInput input(monitor);
        NFileWriter out(request.archivePath);
        choice.writer->Write(job, input, out);
        if(this->isCancelRequested)
        {
            throw NArchiveError(NArchiveErrorKind::CANCELED);
        }
        out.Commit();
    }
    catch(const NArchiveError& exception)
    {
        error = exception.GetPackMessageText();
    }
    catch(const std::exception&)
    {
        error = NArchiveError(NArchiveErrorKind::TOO_LARGE).GetMessageText(); // out of memory
    }
    return error;
}

bool NArchiveHub::StartJob(const QString& archivePath, NJobState newState)
{
    if(this->state != NJobState::IDLE)
    {
        return false;
    }
    if(!QFileInfo(archivePath).isFile())
    {
        emit failed(Text("error.notFound", QDir::toNativeSeparators(archivePath)));
        return false;
    }
    if(this->lastArchive != archivePath)
    {
        this->lastArchive = archivePath;
        this->password.clear();
    }
    this->isCancelRequested = false;
    SetState(newState);
    return true;
}

void NArchiveHub::SetState(NJobState newState)
{
    this->state = newState;
    emit stateChanged(newState);
}

void NArchiveHub::OnListed(const NOpenResult& result)
{
    SetState(NJobState::IDLE);
    if(result.archive)
    {
        this->openArchive = result.archive;
        emit archiveOpened(result.archive->path, result.archive->reader->GetEntries());
    }
    else
    {
        ReportFailure(result.error, result.passwordProblem);
    }
}

void NArchiveHub::OnExtracted(const QString& targetDir, const NExtractResult& result)
{
    SetState(NJobState::IDLE);
    if(result.isOk)
    {
        emit extractFinished(targetDir);
    }
    else
    {
        ReportFailure(result.error, result.passwordProblem);
    }
}

void NArchiveHub::OnPacked(const QString& archivePath, const QString& error)
{
    SetState(NJobState::IDLE);
    if(error.isEmpty())
    {
        emit packFinished(archivePath);
    }
    else
    {
        ReportFailure(error, std::nullopt);
    }
}

void NArchiveHub::ReportFailure(const QString& error, std::optional<NArchiveErrorKind> passwordProblem)
{
    if(this->isCancelRequested)
    {
        emit jobCanceled();
    }
    else if(passwordProblem)
    {
        emit passwordNeeded(this->lastArchive, *passwordProblem == NArchiveErrorKind::WRONG_PASSWORD);
    }
    else
    {
        emit failed(error);
    }
}

}
