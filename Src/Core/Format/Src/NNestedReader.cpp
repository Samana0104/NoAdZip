#include "NNestedReader.h"

namespace NoAdZip
{

namespace
{

// Gives the entries of one archive their numbers in the whole list.
class NShiftedSink final : public NEntrySink
{
public:
    NShiftedSink(NEntrySink& sink, qsizetype firstEntry)
        : sink(sink)
        , firstEntry(firstEntry)
    {
    }

    void WriteEntry(qsizetype index, NByteSource& data) override
    {
        this->sink.WriteEntry(this->firstEntry + index, data);
    }

private:
    NEntrySink& sink;
    qsizetype firstEntry = 0;
};

}

void NNestedReader::Add(NArchiveReaderPtr reader, const std::function<QString(const QString& path)>& rename)
{
    NPart part;
    part.firstEntry = this->entries.size();
    part.firstGroup = this->groupCount;
    for(NArchiveEntry entry : reader->GetEntries())
    {
        entry.path = rename(entry.path);
        if(entry.isHardLink)
        {
            entry.linkTarget = rename(entry.linkTarget);
        }
        this->entries.push_back(std::move(entry));
    }
    this->groupCount += reader->GetGroupCount();
    part.reader = std::move(reader);
    this->parts.push_back(std::move(part));
}

size_t NNestedReader::GetGroupCount() const
{
    return this->groupCount;
}

quint64 NNestedReader::GetGroupMemory() const
{
    quint64 memory = 0;
    for(const NPart& part : this->parts)
    {
        memory = std::max(memory, part.reader->GetGroupMemory());
    }
    return memory;
}

std::optional<NArchiveError> NNestedReader::GetListError() const
{
    std::optional<NArchiveError> error;
    for(const NPart& part : this->parts)
    {
        if(!error)
        {
            error = part.reader->GetListError();
        }
    }
    return error;
}

void NNestedReader::CheckPassword() const
{
    for(const NPart& part : this->parts)
    {
        part.reader->CheckPassword();
    }
}

void NNestedReader::ReadGroup(size_t group, NEntrySink& sink) const
{
    const auto next = std::ranges::upper_bound(this->parts, group, {}, &NPart::firstGroup);
    const NPart& part = *std::prev(next);
    NShiftedSink shiftedSink(sink, part.firstEntry);
    part.reader->ReadGroup(group - part.firstGroup, shiftedSink);
}

}
