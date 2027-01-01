#include "NVolumeReader.h"

#include <QStringBuilder>

#include "NEntrySource.h"
#include "NMemorySource.h"

namespace NoAdZip
{

NVolumeReader::NVolumeReader(NVolumePtr newVolume)
    : volume(std::move(newVolume))
{
    AddDirectory(this->volume->GetRoot(), {}, 0);
    this->directories = {};
    this->linkedFiles = {};
}

size_t NVolumeReader::GetGroupCount() const
{
    return this->files.size();
}

std::optional<NArchiveError> NVolumeReader::GetListError() const
{
    return this->listError;
}

void NVolumeReader::ReadGroup(size_t group, NEntrySink& sink) const
{
    const NFile& file = this->files[group];
    const quint64 size = static_cast<quint64>(this->entries.at(file.entry).size);
    const NSourcePtr source = size > 0 ? this->volume->OpenData(file.id) : std::make_unique<NMemorySource>(QByteArray());
    NEntrySource data(*source, size, std::nullopt);
    sink.WriteEntry(file.entry, data);
}

void NVolumeReader::AddDirectory(quint64 id, const QString& path, int depth)
{
    constexpr int MAX_DEPTH = 256;
    if(depth > MAX_DEPTH || this->directories.contains(id))
    {
        ThrowDamaged(); // a loop
    }
    this->directories.insert(id);
    for(const NVolume::NName& name : this->volume->ReadNames(id))
    {
        if(name.name == QLatin1String(".") || name.name == QLatin1String(".."))
        {
            continue;
        }
        if(name.name.isEmpty() || name.name.contains(QLatin1Char('/')) || name.name.contains(QChar(0)))
        {
            ThrowDamaged();
        }
        try
        {
            AddNode(name, path % name.name, depth); // % allocates no spare memory
        }
        catch(const NArchiveError& error)
        {
            // The other files can still be extracted.
            if(error.GetKind() != NArchiveErrorKind::DAMAGED && error.GetKind() != NArchiveErrorKind::CHECKSUM && error.GetKind() != NArchiveErrorKind::UNSUPPORTED)
            {
                throw;
            }
            this->listError = error;
        }
    }
}

void NVolumeReader::AddNode(const NVolume::NName& name, const QString& path, int depth)
{
    constexpr qsizetype MAX_ENTRIES = 10'000'000;  // a disk with a system on it can have millions
    constexpr qint64 MAX_TEXT = qint64{ 2 } << 30; // characters of all paths together
    std::optional<NVolume::NNode> node = this->volume->ReadNode(name.id);
    if(!node)
    {
        return;
    }
    this->textSize += path.size();
    if(this->entries.size() >= MAX_ENTRIES || this->textSize > MAX_TEXT)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NArchiveEntry& entry = node->entry;
    entry.path = path;
    const bool isDirectory = entry.isDirectory;
    if(node->hasLinks)
    {
        const auto first = this->linkedFiles.constFind(name.id);
        if(first != this->linkedFiles.cend())
        {
            entry.isHardLink = true;
            entry.linkTarget = this->entries.at(*first).path;
            node->hasData = false;
        }
        else
        {
            this->linkedFiles.insert(name.id, this->entries.size());
        }
    }
    if(node->hasData)
    {
        this->files.push_back({ this->entries.size(), name.id });
    }
    this->entries.push_back(std::move(entry));
    if(isDirectory)
    {
        AddDirectory(name.id, path + QLatin1Char('/'), depth + 1);
    }
}

}
