#include "NFileWriter.h"

#include <QDir>
#include <QFileInfo>

#include "NArchiveError.h"

namespace NoAdZip
{

NFileWriter::NFileWriter(const QString& path)
    : file(path)
{
    if(!this->file.open(QIODevice::WriteOnly))
    {
        ThrowFailed();
    }
}

void NFileWriter::Write(const quint8* data, size_t size)
{
    if(this->file.write(reinterpret_cast<const char*>(data), static_cast<qint64>(size)) != static_cast<qint64>(size))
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
    if(!this->file.seek(static_cast<qint64>(offset)))
    {
        ThrowFailed();
    }
    Write(data.data(), data.size());
    this->pos = end;
    if(!this->file.seek(static_cast<qint64>(end)))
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
    const QFileInfo info(this->file.fileName());
    const QString path = info.path() + QLatin1Char('/') + info.completeBaseName() + QLatin1Char('.') + suffix;
    if(QFileInfo::exists(path) && !info.exists())
    {
        throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(path));
    }
    this->neighbors.push_back(std::make_unique<NFileWriter>(path));
    return *this->neighbors.back();
}

QString NFileWriter::GetPath() const
{
    const QString path = this->file.fileName();
    return path;
}

void NFileWriter::Commit()
{
    for(const std::unique_ptr<NFileWriter>& neighbor : this->neighbors)
    {
        neighbor->Commit();
    }
    if(!this->file.commit())
    {
        ThrowFailed();
    }
}

void NFileWriter::ThrowFailed() const
{
    throw NArchiveError(NArchiveErrorKind::WRITE_FAILED, QDir::toNativeSeparators(this->file.fileName()));
}

}
