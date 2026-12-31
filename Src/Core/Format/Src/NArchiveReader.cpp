#include "NArchiveReader.h"

namespace NoAdZip
{

const QList<NArchiveEntry>& NArchiveReader::GetEntries() const
{
    return this->entries;
}

void NArchiveReader::RenameEntries(const std::function<QString(const QString& path)>& rename)
{
    for(NArchiveEntry& entry : this->entries)
    {
        entry.path = rename(entry.path);
        if(entry.isHardLink)
        {
            entry.linkTarget = rename(entry.linkTarget);
        }
    }
}

quint64 NArchiveReader::GetGroupMemory() const
{
    return 0;
}

std::optional<NArchiveError> NArchiveReader::GetListError() const
{
    return std::nullopt;
}

void NArchiveReader::CheckPassword() const
{
}

}
