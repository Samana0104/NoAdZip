#include "NFileWriter.h"

#include <QDir>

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

void NFileWriter::Commit()
{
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
