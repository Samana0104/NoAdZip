#include "NPackCollector.h"

#include <QDir>
#include <QTimeZone>

#include "NArchiveError.h"

namespace NoAdZip
{

NPackCollector::NPackCollector(const QString& excludedFile, const std::atomic_bool& isCanceled)
    : excludedFile(QFileInfo(excludedFile).absoluteFilePath())
    , isCanceled(isCanceled)
{
}

QList<NPackItem> NPackCollector::Collect(const QStringList& paths, bool isRoot, const QString& excludedFile, const std::atomic_bool& isCanceled)
{
    NPackCollector collector(excludedFile, isCanceled);
    for(const QString& path : paths)
    {
        const QFileInfo info(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
        if(!info.exists() && !info.isSymbolicLink())
        {
            throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(path));
        }
        // A whole drive has no name.
        if(info.isRoot() || (isRoot && paths.size() == 1 && info.isDir() && !info.isSymbolicLink()))
        {
            collector.AddFolder(info.absoluteFilePath(), {});
        }
        else
        {
            collector.Add(info, collector.MakeUnique(info.fileName()));
        }
    }
    return collector.items;
}

QString NPackCollector::MakeUnique(const QString& name)
{
    QString result = name;
    for(int number = 2; this->usedNames.contains(result.toCaseFolded()); number++)
    {
        const QFileInfo info(name);
        const QString suffix = info.completeSuffix();
        result = suffix.isEmpty() || info.baseName().isEmpty() ? QStringLiteral("%1 (%2)").arg(name).arg(number) : QStringLiteral("%1 (%2).%3").arg(info.baseName()).arg(number).arg(suffix);
    }
    this->usedNames.insert(result.toCaseFolded());
    return result;
}

void NPackCollector::Add(const QFileInfo& info, const QString& path)
{
    if(this->isCanceled)
    {
        throw NArchiveError(NArchiveErrorKind::CANCELED);
    }
    if(info.absoluteFilePath() == this->excludedFile)
    {
        return;
    }
    NPackItem item;
    item.source = info.absoluteFilePath();
    item.path = path;
    item.modified = info.lastModified(QTimeZone::UTC); // local time takes long
    // Links are stored as links, so they can neither lead in a circle nor to files outside.
    if(info.isSymbolicLink() || info.isJunction())
    {
        item.linkTarget = QDir::fromNativeSeparators(info.isJunction() ? info.junctionTarget() : info.readSymLink());
        this->items.push_back(item);
        return;
    }
    if(info.isDir())
    {
        item.isDirectory = true;
        this->items.push_back(item);
        AddFolder(item.source, path);
        return;
    }
    if(info.isFile())
    {
        item.size = static_cast<quint64>(info.size());
#ifndef Q_OS_WIN
        // Windows calls every .exe executable, which says nothing about the permissions.
        item.isExecutable = info.isExecutable();
#endif
        this->items.push_back(item);
    }
}

void NPackCollector::AddFolder(const QString& source, const QString& path)
{
    const QDir folder(source);
    const QFileInfoList children = folder.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    for(const QFileInfo& child : children)
    {
        Add(child, path.isEmpty() ? child.fileName() : path + QLatin1Char('/') + child.fileName());
    }
}

}
