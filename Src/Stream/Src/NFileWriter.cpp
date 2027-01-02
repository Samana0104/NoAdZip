#include "NFileWriter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSaveFile>

#include "NArchiveError.h"

namespace NoAdZip
{

NFileWriter::NFileWriter(const QString& path)
    : path(path)
{
    Open();
}

NFileWriter::~NFileWriter()
{
    if(!this->isCommitted && this->file)
    {
        if(QFile* const newFile = qobject_cast<QFile*>(this->file.get()))
        {
            newFile->remove();
        }
    }
}

void NFileWriter::Open()
{
    if(QFileInfo::exists(this->path))
    {
        this->file = std::make_unique<QSaveFile>(this->path);
        if(!this->file->open(QIODevice::WriteOnly))
        {
            ThrowFailed();
        }
        return;
    }
    constexpr int MAX_ATTEMPTS = 16; // if there is already a file with the same name
    for(int attempt = 0; attempt < MAX_ATTEMPTS; attempt++)
    {
        const QString suffix = QString::number(QRandomGenerator::global()->generate(), 36);
        auto newFile = std::make_unique<QFile>(this->path + QLatin1Char('.') + suffix);
        if(newFile->open(QIODevice::WriteOnly | QIODevice::NewOnly))
        {
            this->file = std::move(newFile);
            return;
        }
    }
    ThrowFailed();
}

void NFileWriter::Write(const quint8* data, size_t size)
{
    if(this->file->write(reinterpret_cast<const char*>(data), static_cast<qint64>(size)) != static_cast<qint64>(size))
    {
        ThrowFailed();
    }
    this->pos += size;
    if(this->watcher)
    {
        this->watcher({ data, size });
    }
}

void NFileWriter::SetWatcher(std::function<void(std::span<const quint8>)> newWatcher)
{
    this->watcher = std::move(newWatcher);
}

void NFileWriter::WriteAt(quint64 offset, std::span<const quint8> data)
{
    const quint64 end = this->pos;
    if(!this->file->seek(static_cast<qint64>(offset)))
    {
        ThrowFailed();
    }
    Write(data.data(), data.size());
    this->pos = end;
    if(!this->file->seek(static_cast<qint64>(end)))
    {
        ThrowFailed();
    }
}

quint64 NFileWriter::GetPos() const
{
    return this->pos;
}

NFileWriter& NFileWriter::AddNeighbor(const QString& suffix)
{
    const QFileInfo info(this->path);
    const QString neighborPath = info.path() + QLatin1Char('/') + info.completeBaseName() + QLatin1Char('.') + suffix;
    if(QFileInfo::exists(neighborPath) && !info.exists())
    {
        throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(neighborPath));
    }
    this->neighbors.push_back(std::make_unique<NFileWriter>(neighborPath));
    return *this->neighbors.back();
}

QString NFileWriter::GetPath() const
{
    return this->path;
}

void NFileWriter::Commit()
{
    for(const std::unique_ptr<NFileWriter>& neighbor : this->neighbors)
    {
        neighbor->Commit();
    }
    bool isSaved = false;
    if(QSaveFile* const saveFile = qobject_cast<QSaveFile*>(this->file.get()))
    {
        isSaved = saveFile->commit();
    }
    else if(QFile* const newFile = qobject_cast<QFile*>(this->file.get()))
    {
        newFile->close(); // writes the rest, so it can fail too
        isSaved = newFile->error() == QFileDevice::NoError && newFile->rename(this->path);
    }
    if(!isSaved)
    {
        ThrowFailed();
    }
    this->isCommitted = true;
}

void NFileWriter::ThrowFailed() const
{
    throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(this->path));
}

}
