#include "NRunSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NRunSource::NRunSource(NFileReaderPtr file, std::vector<NDataRun> runs)
    : file(std::move(file))
    , runs(std::move(runs))
{
}

size_t NRunSource::Read(quint8* out, size_t size)
{
    while(this->index < this->runs.size() && this->runs[this->index].size == 0)
    {
        this->index++;
    }
    size_t count = 0;
    if(this->index < this->runs.size())
    {
        NDataRun& run = this->runs[this->index];
        count = static_cast<size_t>(std::min<quint64>(size, run.size));
        if(run.offset)
        {
            count = this->file->ReadAt(*run.offset, out, count);
            *run.offset += count;
        }
        else
        {
            std::memset(out, 0, count);
        }
        run.size -= count;
    }
    return count;
}

void NRunSource::Skip(quint64 size)
{
    while(size > 0)
    {
        if(this->index == this->runs.size())
        {
            ThrowDamaged();
        }
        NDataRun& run = this->runs[this->index];
        const quint64 count = std::min(size, run.size);
        if(run.offset)
        {
            *run.offset += count;
        }
        run.size -= count;
        size -= count;
        this->index += run.size == 0 ? 1 : 0;
    }
}

QByteArray NRunSource::ReadAll(const NFileReaderPtr& file, const std::vector<NDataRun>& runs, quint64 maxSize)
{
    quint64 size = 0;
    for(const NDataRun& run : runs)
    {
        const quint64 fileSize = file->GetSize();
        if(run.size > maxSize - size || (run.offset && (*run.offset > fileSize || run.size > fileSize - *run.offset)))
        {
            ThrowDamaged();
        }
        size += run.size;
    }
    QByteArray data(static_cast<qsizetype>(size), Qt::Uninitialized);
    NRunSource(file, runs).ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(size));
    return data;
}

void NRunSource::Cut(std::vector<NDataRun>& runs, quint64 size)
{
    size_t count = 0;
    while(size > 0)
    {
        if(count == runs.size())
        {
            ThrowDamaged();
        }
        runs[count].size = std::min(runs[count].size, size);
        size -= runs[count].size;
        count++;
    }
    runs.resize(count);
}

}
