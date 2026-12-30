#include "NArchiveReader.h"

namespace NoAdZip
{

const QList<NArchiveEntry>& NArchiveReader::GetEntries() const
{
    return this->entries;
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
