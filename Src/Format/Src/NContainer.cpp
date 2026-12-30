#include "NContainer.h"

#include "NFileSource.h"

namespace NoAdZip
{

NContainer::NContainer(NFileReaderPtr file, quint64 offset)
    : file(std::move(file))
    , fileOffset(offset)
{
}

NContainer::NContainer(NPackedReader::NOpenStream open, quint64 memory)
    : open(std::move(open))
    , memory(memory)
    , keptData(std::make_shared<NKeptData>())
{
}

NSourcePtr NContainer::Open() const
{
    NSourcePtr source;
    if(this->file)
    {
        source = std::make_unique<NFileSource>(this->file, this->fileOffset, this->file->GetSize() - this->fileOffset);
    }
    else
    {
        source = std::make_unique<NKeepingSource>(this->open(), this->keptData);
    }
    return source;
}

void NContainer::AddFile(NPackedReader& reader, NArchiveEntry entry, NPackedFile packed) const
{
    if(this->file)
    {
        const quint64 offset = this->fileOffset + packed.offset;
        const quint64 size = packed.size.value_or(0);
        reader.AddStream([file = this->file, offset, size]
                         {
                             NSourcePtr source = std::make_unique<NFileSource>(file, offset, size);
                             return source;
                         });
        packed.offset = 0;
    }
    else if(reader.GetGroupCount() == 0)
    {
        reader.AddStream(this->open, this->memory);
    }
    reader.AddFile(std::move(entry), std::move(packed));
}

void NContainer::Finish(NPackedReader& reader) const
{
    if(this->keptData && this->keptData->IsComplete())
    {
        reader.SplitStreams([data = this->keptData](quint64 offset, quint64 size)
                            {
                                NSourcePtr source = std::make_unique<NKeptSource>(data, offset, size);
                                return source;
                            });
    }
}

}
