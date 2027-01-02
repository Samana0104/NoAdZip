#include "NPackInput.h"

#include <QDir>
#include <QFile>

#include "NArchiveError.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

// Reads any part of a file on the disk. Each thread that reads at the same time gets a file of its own.
class NDiskFile final
{
public:
    NDiskFile(const NPackItem& item, const NPackMonitor& monitor)
        : path(item.source)
        , size(item.size)
        , monitor(monitor)
    {
    }

    // Opens the file already now, to find out if that is possible.
    void Open()
    {
        PutBack(TakeFile());
    }

    // Throws READ_FAILED if the file got shorter.
    void Read(quint64 offset, std::span<quint8> out)
    {
        constexpr size_t MAX_STEP = 1024 * 1024; // so that canceling does not take long
        const bool isEnd = offset + out.size() >= this->size;
        std::unique_ptr<QFile> file = TakeFile();
        if(file->pos() != static_cast<qint64>(offset) && !file->seek(static_cast<qint64>(offset)))
        {
            ThrowFailed();
        }
        while(!out.empty())
        {
            const size_t wanted = std::min(out.size(), MAX_STEP);
            const qint64 count = file->read(reinterpret_cast<char*>(out.data()), static_cast<qint64>(wanted));
            if(count <= 0)
            {
                ThrowFailed(); // shorter than before
            }
            out = out.subspan(static_cast<size_t>(count));
            this->monitor.Advance(0); // it only counts what is packed
        }
        // Many files can be waiting for the same work, so the file is closed when it is not needed anymore.
        if(!isEnd)
        {
            PutBack(std::move(file));
        }
    }

    [[nodiscard]] quint64 GetSize() const
    {
        return this->size;
    }

private:
    [[nodiscard]] std::unique_ptr<QFile> TakeFile()
    {
        std::unique_ptr<QFile> file;
        {
            const std::scoped_lock lock(this->mutex);
            if(!this->files.empty())
            {
                file = std::move(this->files.back());
                this->files.pop_back();
            }
        }
        if(!file)
        {
            file = std::make_unique<QFile>(this->path);
            if(!file->open(QIODevice::ReadOnly | QIODevice::Unbuffered))
            {
                ThrowFailed();
            }
        }
        return file;
    }

    void PutBack(std::unique_ptr<QFile> file)
    {
        const std::scoped_lock lock(this->mutex);
        this->files.push_back(std::move(file));
    }

    [[noreturn]] void ThrowFailed() const
    {
        throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(this->path));
    }

    QString path;
    quint64 size;
    const NPackMonitor& monitor;
    std::mutex mutex;
    std::vector<std::unique_ptr<QFile>> files; // open, but not in use
};

class NDiskSource final : public NByteSource
{
public:
    NDiskSource(const NPackItem& item, const NPackMonitor& monitor)
        : file(std::make_shared<NDiskFile>(item, monitor))
    {
        this->file->Open();
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = GetNextSize(size);
        if(count > 0)
        {
            this->file->Read(this->pos, { out, count });
            this->pos += count;
        }
        return count;
    }

    [[nodiscard]] std::optional<NTakenPart> Take(size_t size) override
    {
        NTakenPart part;
        part.size = GetNextSize(size);
        part.read = [file = this->file, offset = this->pos, count = part.size](quint8* out)
        {
            if(count > 0)
            {
                file->Read(offset, { out, count });
            }
        };
        this->pos += part.size;
        return part;
    }

private:
    [[nodiscard]] size_t GetNextSize(size_t size) const
    {
        const size_t count = static_cast<size_t>(std::min<quint64>(size, this->file->GetSize() - this->pos));
        return count;
    }

    std::shared_ptr<NDiskFile> file;
    quint64 pos = 0;
};

}

NPackInput::NPackInput(const NPackMonitor& monitor)
    : monitor(monitor)
{
}

const NPackMonitor& NPackInput::GetMonitor() const
{
    return this->monitor;
}

NSourcePtr NPackInput::Open(const NPackItem& item) const
{
    NSourcePtr source;
    if(item.IsLink())
    {
        source = std::make_unique<NMemorySource>(item.linkTarget.toUtf8());
    }
    else if(item.made)
    {
        source = std::make_unique<NMemorySource>(*item.made);
    }
    else
    {
        source = std::make_unique<NDiskSource>(item, this->monitor);
    }
    return source;
}

NPackInput::NReadPart NPackInput::MakeReader(const NPackItem& item) const
{
    NReadPart reader;
    if(item.IsLink() || item.made)
    {
        reader = [data = item.IsLink() ? item.linkTarget.toUtf8() : *item.made](quint64 offset, std::span<quint8> out)
        {
            std::memcpy(out.data(), data.constData() + offset, out.size());
        };
    }
    else
    {
        reader = [file = std::make_shared<NDiskFile>(item, this->monitor)](quint64 offset, std::span<quint8> out)
        {
            file->Read(offset, out);
        };
    }
    return reader;
}

void NPackInput::Copy(const NPackItem& item, NByteSink& sink) const
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(static_cast<size_t>(std::min<quint64>(BUFFER_SIZE, GetSize(item))));
    const NSourcePtr source = Open(item);
    for(quint64 left = GetSize(item); left > 0;)
    {
        const std::span<quint8> part = std::span(buffer).first(static_cast<size_t>(std::min<quint64>(left, buffer.size())));
        source->ReadExact(part.data(), part.size());
        sink.Write(part);
        this->monitor.Advance(part.size());
        left -= part.size();
    }
}

QByteArray NPackInput::Read(const NPackItem& item, quint64 maxSize) const
{
    const quint64 size = GetSize(item);
    if(size > maxSize)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray data(static_cast<qsizetype>(size), Qt::Uninitialized);
    Open(item)->ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(size));
    this->monitor.Advance(size);
    return data;
}

quint64 NPackInput::GetSize(const NPackItem& item)
{
    quint64 size = item.isDirectory ? 0 : item.size;
    if(item.IsLink())
    {
        size = static_cast<quint64>(item.linkTarget.toUtf8().size());
    }
    return size;
}

}
