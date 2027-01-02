#include "NExtractor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThreadPool>

#include "NDataManager.h"
#include "NNameDecoder.h"
#include "NSafePath.h"
#include "NSpareThreads.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace NoAdZip
{

namespace
{

constexpr size_t WRITE_SIZE = 256 * 1024;
constexpr quint64 MAX_TOTAL_MEMORY = 3ULL * 1024 * 1024 * 1024; // for the decoders of all threads
constexpr size_t MAX_LINK_SIZE = 32 * 1024;
constexpr int MAX_NAME_NUMBER = 10000;
constexpr size_t MAX_TAKEN_GROUPS = 64;

// "folder/name.txt" → "folder/name (2).txt"
QString AddNumber(const QString& path, int number)
{
    const QFileInfo info(path);
    const QString suffix = info.completeSuffix();
    const QString base = suffix.isEmpty() || info.baseName().isEmpty() ? info.fileName() : info.baseName();
    const QString ending = base == info.fileName() ? QString() : QLatin1Char('.') + suffix;
    return QStringLiteral("%1/%2 (%3)%4").arg(info.path(), base, QString::number(number), ending);
}

bool MakeSymbolicLink(const QString& target, const QString& linkPath)
{
#ifdef Q_OS_WIN
    // Works in developer mode or as administrator.
    const QString nativeTarget = QDir::toNativeSeparators(target);
    const QString nativeLink = QDir::toNativeSeparators(linkPath);
    const QFileInfo targetInfo(QFileInfo(linkPath).dir(), target);
    DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    if(targetInfo.isDir())
    {
        flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
    }
    bool isMade = CreateSymbolicLinkW(reinterpret_cast<LPCWSTR>(nativeLink.utf16()), reinterpret_cast<LPCWSTR>(nativeTarget.utf16()), flags) != 0;
    // Otherwise a copy is the closest thing.
    if(!isMade && targetInfo.isFile())
    {
        isMade = QFile::copy(targetInfo.filePath(), linkPath);
    }
#else
    const bool isMade = QFile::link(target, linkPath);
#endif
    return isMade;
}

}

NExtractor::NExtractor(const NArchiveReader& reader, const QString& targetDir, NProgressCallback onProgress)
    : reader(reader)
    , targetDir(targetDir)
    , onProgress(std::move(onProgress))
    , isDone(static_cast<size_t>(reader.GetEntries().size()))
{
}

NExtractResult NExtractor::Run()
{
    try
    {
        QDir().mkpath(this->targetDir);
        this->targetDir = NSafePath::GetRealPath(this->targetDir);
        if(this->targetDir.isEmpty())
        {
            throw NArchiveError(NArchiveErrorKind::WRITE_FAILED);
        }
        if(this->targetDir.endsWith(QLatin1Char('/')))
        {
            this->targetDir.chop(1); // root folder
        }
        for(const NArchiveEntry& entry : this->reader.GetEntries())
        {
            this->hasHardLinks = this->hasHardLinks || entry.isHardLink;
        }

        CreateDirectories();
        const size_t threadCount = GetThreadCount();
        this->ranges.resize(threadCount);
        {
            // Threads of Qt, not std::jthread: QFile makes Qt watch foreign threads, which takes long for each of them.
            QThreadPool pool;
            pool.setMaxThreadCount(static_cast<int>(threadCount));
            for(size_t index = 1; index < threadCount; index++)
            {
                pool.start([this, index]
                           {
                               RunGroups(index);
                           });
            }
            RunGroups(0);
            pool.waitForDone();
        }
        // Links come last, so no file is ever written through a link from the archive.
        if(!this->isAborted)
        {
            CreateLinks();
        }
        const std::optional<NArchiveError> listError = this->reader.GetListError();
        if(listError)
        {
            ReportError(*listError);
        }
    }
    catch(const NArchiveError& error)
    {
        ReportError(error);
    }
    const NExtractResult result = MakeResult();
    return result;
}

size_t NExtractor::GetThreadCount() const
{
    size_t count = std::clamp<size_t>(this->reader.GetGroupCount(), 1, std::max(1U, std::thread::hardware_concurrency()));
    const quint64 groupMemory = this->reader.GetGroupMemory();
    if(groupMemory > 0)
    {
        count = static_cast<size_t>(std::clamp<quint64>(MAX_TOTAL_MEMORY / groupMemory, 1, count));
    }
    return count;
}

void NExtractor::RunGroups(size_t thread)
{
    const NSpareThreads::NBusy busy;
    while(!this->isAborted)
    {
        const std::optional<size_t> group = TakeGroup(thread);
        if(!group)
        {
            break;
        }
        try
        {
            this->reader.ReadGroup(*group, *this);
        }
        catch(const NArchiveError& error)
        {
            ReportError(error);
        }
        catch(const std::bad_alloc&)
        {
            ReportError(NArchiveError(NArchiveErrorKind::TOO_LARGE));
        }
    }
}

std::optional<size_t> NExtractor::TakeGroup(size_t thread)
{
    const size_t groupCount = this->reader.GetGroupCount();
    const std::scoped_lock lock(this->groupMutex);
    NGroupRange& own = this->ranges[thread];
    if(own.next == own.end && this->nextGroup < groupCount)
    {
        const size_t count = std::clamp<size_t>((groupCount - this->nextGroup) / this->ranges.size(), 1, MAX_TAKEN_GROUPS);
        own = { this->nextGroup, this->nextGroup + count };
        this->nextGroup += count;
    }
    if(own.next == own.end)
    {
        // Take half of what the thread with the most work has left.
        NGroupRange& longest = *std::ranges::max_element(this->ranges, {}, [](const NGroupRange& range)
                                                         {
                                                             return range.end - range.next;
                                                         });
        const size_t middle = longest.next + (longest.end - longest.next) / 2;
        own = { middle, std::exchange(longest.end, middle) };
    }

    std::optional<size_t> group;
    if(own.next < own.end)
    {
        group = own.next++;
    }
    return group;
}

void NExtractor::WriteEntry(qsizetype index, NByteSource& data)
{
    const NArchiveEntry& entry = this->reader.GetEntries().at(index);
    if(entry.isLinkData)
    {
        ReadLinkTarget(index, data);
        return;
    }
    QFile file;
    try
    {
        OpenNewFile(file, PreparePath(entry.path));
    }
    catch(const NArchiveError& error)
    {
        ReportError(error); // the next entries can still be fine
        return;
    }

    try
    {
        const auto buffer = std::make_unique_for_overwrite<quint8[]>(WRITE_SIZE);
        while(true)
        {
            const size_t count = data.Read(buffer.get(), WRITE_SIZE);
            if(!this->onProgress() || this->isAborted)
            {
                throw NArchiveError(NArchiveErrorKind::CANCELED);
            }
            if(count == 0)
            {
                break;
            }
            if(file.write(reinterpret_cast<const char*>(buffer.get()), static_cast<qint64>(count)) != static_cast<qint64>(count))
            {
                this->isAborted = true; // most likely the disk is full
                throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(file.fileName()));
            }
        }
    }
    catch(const NArchiveError& error)
    {
        // Do not leave a file with wrong or missing data.
        file.remove();
        const bool isBadData = error.GetKind() == NArchiveErrorKind::CHECKSUM || error.GetKind() == NArchiveErrorKind::DAMAGED;
        if(entry.isEncrypted && isBadData)
        {
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
        }
        if(error.GetKind() != NArchiveErrorKind::CHECKSUM)
        {
            throw;
        }
        // All data of the entry was read, so the next entries can still be fine.
        ReportError(error);
        return;
    }
    catch(...)
    {
        file.remove();
        throw;
    }

    if(entry.modified.isValid())
    {
        file.setFileTime(entry.modified, QFileDevice::FileModificationTime);
    }
    if(entry.isExecutable)
    {
        file.setPermissions(file.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser | QFileDevice::ExeGroup | QFileDevice::ExeOther);
    }
    this->isDone[static_cast<size_t>(index)] = 1;
    if(this->hasHardLinks)
    {
        const std::scoped_lock lock(this->mutex);
        this->writtenFiles.insert(entry.path, file.fileName());
    }
}

void NExtractor::CreateDirectories()
{
    const QList<NArchiveEntry>& entries = this->reader.GetEntries();
    for(qsizetype index = 0; index < entries.size(); index++)
    {
        if(!entries.at(index).isDirectory)
        {
            continue;
        }
        if(!this->onProgress())
        {
            throw NArchiveError(NArchiveErrorKind::CANCELED);
        }
        const std::optional<QString> path = NSafePath::Clean(entries.at(index).path);
        if(!path)
        {
            ReportError(NArchiveError(NArchiveErrorKind::UNSAFE_PATH, entries.at(index).path));
            continue;
        }
        MakeDirectory(*path);
        this->isDone[static_cast<size_t>(index)] = 1;
    }
}

void NExtractor::CreateLinks()
{
    const QList<NArchiveEntry>& entries = this->reader.GetEntries();
    for(qsizetype index = 0; index < entries.size(); index++)
    {
        const NArchiveEntry& entry = entries.at(index);
        const QString target = entry.isLinkData ? this->linkTargets.value(index) : entry.linkTarget;
        if(target.isEmpty() || this->isDone[static_cast<size_t>(index)])
        {
            continue;
        }
        try
        {
            CreateLink(entry, target);
            this->isDone[static_cast<size_t>(index)] = 1;
        }
        catch(const NArchiveError& error)
        {
            ReportError(error);
        }
    }
}

void NExtractor::ReadLinkTarget(qsizetype index, NByteSource& data)
{
    QByteArray target(MAX_LINK_SIZE, Qt::Uninitialized);
    try
    {
        target.truncate(static_cast<qsizetype>(data.ReadFully(reinterpret_cast<quint8*>(target.data()), MAX_LINK_SIZE)));
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::CHECKSUM)
        {
            throw;
        }
        ReportError(error);
        return;
    }
    const std::scoped_lock lock(this->mutex);
    this->linkTargets.insert(index, NNameDecoder::Decode(target));
}

void NExtractor::CreateLink(const NArchiveEntry& entry, const QString& target)
{
    const QString path = PreparePath(entry.path);
    if(QFileInfo::exists(path) || QFileInfo(path).isSymLink())
    {
        throw NArchiveError(NArchiveErrorKind::LINK_FAILED, entry.path);
    }

    bool isMade = false;
    if(entry.isHardLink)
    {
        const QString source = this->writtenFiles.value(target);
        isMade = !source.isEmpty() && QFile::copy(source, path);
        if(isMade)
        {
            this->writtenFiles.insert(entry.path, path);
        }
    }
    else
    {
        // Count the folders from where the link really is. Its path may pass through another link.
        const QString realPath = NSafePath::GetRealPath(QFileInfo(path).path()) + QLatin1Char('/');
        const bool isInside = realPath.startsWith(this->targetDir + QLatin1Char('/')) && NSafePath::IsLinkInside(realPath.sliced(this->targetDir.size() + 1), target);
        if(!isInside)
        {
            throw NArchiveError(NArchiveErrorKind::UNSAFE_PATH, QStringLiteral("%1 → %2").arg(entry.path, target));
        }
        isMade = MakeSymbolicLink(target, path);
    }
    if(!isMade)
    {
        throw NArchiveError(NArchiveErrorKind::LINK_FAILED, entry.path);
    }
}

QString NExtractor::PreparePath(const QString& entryPath)
{
    const std::optional<QString> path = NSafePath::Clean(entryPath);
    if(!path || path->isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::UNSAFE_PATH, entryPath);
    }
    const qsizetype separator = path->lastIndexOf(QLatin1Char('/'));
    if(separator > 0)
    {
        MakeDirectory(path->first(separator));
    }
    return this->targetDir + QLatin1Char('/') + *path;
}

void NExtractor::OpenNewFile(QFile& file, const QString& path)
{
    for(int number = 1; number <= MAX_NAME_NUMBER; number++)
    {
        const QString candidate = number == 1 ? path : AddNumber(path, number);
        if(!ReserveName(candidate))
        {
            continue;
        }
        // NewOnly creates the file exclusively. Check for a collision only if creation failed.
        file.setFileName(candidate);
        if(file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered))
        {
            return;
        }
        if(!QFileInfo::exists(candidate))
        {
            break;
        }
    }
    throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(path));
}

bool NExtractor::ReserveName(const QString& path)
{
    // Most file systems of Windows and macOS do not tell upper and lower case apart.
    const QString key = path.toCaseFolded();
    const std::scoped_lock lock(this->mutex);
    const qsizetype oldCount = this->usedNames.size();
    this->usedNames.insert(key);
    return this->usedNames.size() > oldCount;
}

void NExtractor::MakeDirectory(const QString& relativeDir)
{
    const std::scoped_lock lock(this->mutex);
    if(relativeDir.isEmpty() || this->madeDirs.contains(relativeDir))
    {
        return;
    }

    // The target folder may already contain links. Follow them only if they stay inside.
    QString current = this->targetDir;
    const qsizetype rootSize = current.size() + 1;
    const QStringList names = relativeDir.split(QLatin1Char('/'));
    for(const QString& name : names)
    {
        current += QLatin1Char('/') + name;
        const QString relativePath = current.sliced(rootSize);
        if(this->madeDirs.contains(relativePath))
        {
            continue;
        }
        const QFileInfo info(current);
        if(!info.exists() && !info.isSymLink())
        {
            if(!QDir().mkdir(current))
            {
                throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(current));
            }
        }
        else if(!info.isDir())
        {
            throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(current));
        }
        else if(!NSafePath::GetRealPath(current).startsWith(this->targetDir + QLatin1Char('/')))
        {
            throw NArchiveError(NArchiveErrorKind::UNSAFE_PATH, relativeDir);
        }
        // Remember only folders that passed the checks.
        this->madeDirs.insert(relativePath);
    }
}

void NExtractor::ReportError(const NArchiveError& error)
{
    switch(error.GetKind())
    {
    case NArchiveErrorKind::CANCELED:
    case NArchiveErrorKind::READ_FAILED:
        this->isAborted = true;
        break;
    default:
        break;
    }
    const std::scoped_lock lock(this->mutex);
    if(!this->firstError)
    {
        this->firstError = error;
    }
}

NExtractResult NExtractor::MakeResult() const
{
    const qsizetype failedCount = std::count(this->isDone.begin(), this->isDone.end(), quint8{ 0 });
    NExtractResult result;
    result.isOk = failedCount == 0 && !this->firstError;
    if(!result.isOk)
    {
        const NArchiveError error = this->firstError.value_or(NArchiveError(NArchiveErrorKind::DAMAGED));
        const bool hasCount = failedCount > 0 && this->isDone.size() > 1 && !this->isAborted;
        result.error = !hasCount ? error.GetMessageText() : Text("error.someFailed", failedCount, error.GetMessageText());
    }
    return result;
}

}
