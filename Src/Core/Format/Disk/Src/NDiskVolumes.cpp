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

}

NArchiveReaderPtr NDiskVolumes::OpenPartitions(const NFileReaderPtr& disk, const std::vector<NPartition>& partitions)
{
    std::vector<NNamedVolume> volumes;
    for(const NPartition& partition : partitions)
    {
        const auto view = std::make_shared<NFileReader>(disk, std::vector<NExtent>{ { partition.offset, partition.size } });
        volumes.push_back({ QStringLiteral("partition-%1").arg(partition.number), view });
    }
    NArchiveReaderPtr reader = OpenVolumes(volumes);
    return reader;
}

NArchiveReaderPtr NDiskVolumes::OpenVolumes(const std::vector<NNamedVolume>& volumes)
{
    auto result = std::make_unique<NNestedReader>();
    for(const NNamedVolume& item : volumes)
    {
        NArchiveReaderPtr volume = OpenKnown(item.data, false);
        if(!volume)
        {
            result->Add(OpenAsFile(item.data, item.name + QStringLiteral(".img"), std::nullopt), [](const QString& path)
                        {
                            return path;
                        });
            continue;
        }
        const QString prefix = volumes.size() > 1 ? item.name + QLatin1Char('/') : QString();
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
    NArchiveReaderPtr reader = OpenKnown(disk, true);
    if(!reader)
    {
        reader = OpenAsFile(disk, QFileInfo(disk->GetPath()).completeBaseName() + QStringLiteral(".raw"), crc);
    }
    return reader;
}

}
