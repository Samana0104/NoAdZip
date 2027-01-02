#include "NDiskVolumes.h"

#include <QFileInfo>
#include <QStringBuilder>

#include "NApfsFormat.h"
#include "NExtFormat.h"
#include "NFatFormat.h"
#include "NFileSource.h"
#include "NHfsFormat.h"
#include "NIsoFormat.h"
#include "NNestedReader.h"
#include "NNtfsFormat.h"
#include "NPackedReader.h"
#include "NPartitionFormat.h"
#include "NSquashFormat.h"
#include "NVolumeFormat.h"
#include "NVolumeGroup.h"
#include "NWrappedDisk.h"

namespace NoAdZip
{

namespace
{

// Returns nullptr if no file system fits. One that cannot be read counts as unknown, so that at least its image can be extracted.
[[nodiscard]] NArchiveReaderPtr OpenKnown(const NFileReaderPtr& file, bool canHavePartitions)
{
    const NApfsFormat apfs;
    const NHfsFormat hfs;
    const NNtfsFormat ntfs;
    const NExtFormat ext;
    const NSquashFormat squash;
    const NIsoFormat iso;
    const NPartitionFormat partitions;
    const NFatFormat fat;
    std::vector<const NArchiveFormat*> formats{ &apfs, &hfs, &ntfs, &ext, &squash, &iso };
    std::vector<std::unique_ptr<NVolumeFormat>> others;
    for(const NVolumeKind kind : NVolumeFormat::GetKinds())
    {
        others.push_back(std::make_unique<NVolumeFormat>(kind));
        formats.push_back(others.back().get());
    }
    if(canHavePartitions)
    {
        formats.push_back(&partitions);
    }
    formats.push_back(&fat); // the last one, because it has no magic number
    NArchiveReaderPtr reader;
    try
    {
        const auto format = std::ranges::find_if(formats, [&file](const NArchiveFormat* candidate)
                                                 {
                                                     const bool isMatch = candidate->IsMatch(*file);
                                                     return isMatch;
                                                 });
        if(format != formats.end())
        {
            reader = (*format)->Open(file);
        }
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::DAMAGED && error.GetKind() != NArchiveErrorKind::UNSUPPORTED && error.GetKind() != NArchiveErrorKind::CHECKSUM && error.GetKind() != NArchiveErrorKind::TOO_LARGE)
        {
            throw;
        }
    }
    return reader;
}

[[nodiscard]] NArchiveReaderPtr OpenAsFile(const NFileReaderPtr& disk, const QString& name, std::optional<quint32> crc)
{
    auto reader = std::make_unique<NPackedReader>();
    NArchiveEntry entry;
    entry.path = name;
    entry.size = static_cast<qint64>(disk->GetSize());
    reader->AddFile(std::move(entry), disk->GetSize(), crc, [disk]
                    {
                        NSourcePtr source = std::make_unique<NFileSource>(disk, 0, disk->GetSize());
                        return source;
                    });
    return reader;
}

[[nodiscard]] NArchiveReaderPtr OpenProblem(const NDiskVolumes::NNamedVolume& volume)
{
    auto reader = std::make_unique<NPackedReader>();
    NArchiveEntry entry;
    entry.path = volume.name + QStringLiteral(".img");
    entry.size = NArchiveEntry::UNKNOWN_SIZE;
    reader->AddFile(std::move(entry), 0, std::nullopt, [problem = *volume.problem]() -> NSourcePtr
                    {
                        throw NArchiveError(problem);
                    });
    return reader;
}

// Opens what encrypted volumes and groups of volumes hold.
[[nodiscard]] std::vector<NDiskVolumes::NNamedVolume> Unwrap(const std::vector<NDiskVolumes::NNamedVolume>& volumes)
{
    std::vector<NDiskVolumes::NNamedVolume> result;
    std::vector<NFileReaderPtr> members;
    for(NDiskVolumes::NNamedVolume volume : volumes)
    {
        try
        {
            volume.data = NWrappedDisk::Open(volume.data);
        }
        catch(const NArchiveError& error)
        {
            if(volumes.size() == 1 || (error.GetKind() != NArchiveErrorKind::DAMAGED && error.GetKind() != NArchiveErrorKind::UNSUPPORTED && error.GetKind() != NArchiveErrorKind::TOO_LARGE))
            {
                throw;
            }
            volume.problem = error;
        }
        if(!volume.problem && NVolumeGroup::IsMember(*volume.data))
        {
            members.push_back(volume.data);
        }
        else
        {
            result.push_back(std::move(volume));
        }
    }
    if(!members.empty())
    {
        std::vector<NDiskVolumes::NNamedVolume> found = NVolumeGroup::Open(members);
        std::ranges::move(found, std::back_inserter(result));
    }
    return result;
}

}

bool NDiskVolumes::IsWrapped(const NFileReader& disk)
{
    const bool isWrapped = NWrappedDisk::IsMatch(disk) || NVolumeGroup::IsMember(disk);
    return isWrapped;
}

NArchiveReaderPtr NDiskVolumes::OpenPartitions(const NFileReaderPtr& disk, const std::vector<NPartition>& partitions)
{
    std::vector<NNamedVolume> volumes;
    for(const NPartition& partition : partitions)
    {
        const auto view = std::make_shared<NFileReader>(disk, std::vector<NExtent>{ { partition.offset, partition.size } });
        volumes.push_back({ QStringLiteral("partition-%1").arg(partition.number), view, std::nullopt });
    }
    NArchiveReaderPtr reader = OpenVolumes(volumes);
    return reader;
}

NArchiveReaderPtr NDiskVolumes::OpenVolumes(const std::vector<NNamedVolume>& volumes)
{
    auto result = std::make_unique<NNestedReader>();
    const std::vector<NNamedVolume> plain = Unwrap(volumes);
    for(const NNamedVolume& item : plain)
    {
        NArchiveReaderPtr volume = item.problem ? nullptr : OpenKnown(item.data, false);
        if(!volume)
        {
            result->Add(item.problem ? OpenProblem(item) : OpenAsFile(item.data, item.name + QStringLiteral(".img"), std::nullopt), [](const QString& path)
                        {
                            return path;
                        });
            continue;
        }
        const QString prefix = plain.size() > 1 ? item.name + QLatin1Char('/') : QString();
        result->Add(std::move(volume), [prefix](const QString& path)
                    {
                        const QString newPath = prefix % path;
                        return newPath;
                    });
    }
    return result;
}

NArchiveReaderPtr NDiskVolumes::OpenDisk(const NFileReaderPtr& disk, std::optional<quint32> crc)
{
    NArchiveReaderPtr reader;
    if(IsWrapped(*disk))
    {
        NNamedVolume volume;
        volume.name = QFileInfo(disk->GetPath()).completeBaseName();
        volume.data = disk;
        reader = OpenVolumes(std::vector<NNamedVolume>{ volume });
    }
    else
    {
        reader = OpenKnown(disk, true);
    }
    if(!reader)
    {
        reader = OpenAsFile(disk, QFileInfo(disk->GetPath()).completeBaseName() + QStringLiteral(".raw"), crc);
    }
    return reader;
}

}
