#include "NDmgFormat.h"

#include <QFileInfo>

#include "NApfsFormat.h"
#include "NByteParser.h"
#include "NDiskVolumes.h"
#include "NDmgCipher.h"
#include "NDmgImage.h"
#include "NFatFormat.h"
#include "NFileSource.h"
#include "NHfsFormat.h"
#include "NIsoFormat.h"
#include "NNestedReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR = NDmgImage::SECTOR;

using NPartitions = std::vector<NDmgImage::NPartition>;

// The partition map of Apple, on images that are not packed
bool HasAppleMap(const NFileReader& file)
{
    const bool hasMap = file.Peek(0, 2) == "ER" && file.Peek(SECTOR, 2) == "PM";
    return hasMap;
}

NPartitions ReadAppleMap(const NFileReader& file)
{
    constexpr quint32 MAX_PARTITIONS = 256;
    NPartitions partitions;
    quint32 count = 1;
    for(quint32 index = 1; index <= count; index++)
    {
        NByteParser entry(file.ReadBlock(index * SECTOR, SECTOR));
        if(entry.ReadBytes(2) != "PM")
        {
            ThrowDamaged();
        }
        entry.Skip(sizeof(quint16));
        count = std::min(entry.ReadBe32(), MAX_PARTITIONS);
        const quint64 first = entry.ReadBe32();
        const quint64 size = entry.ReadBe32();
        if(first * SECTOR < file.GetSize())
        {
            partitions.push_back({ first * SECTOR, std::min(size * SECTOR, file.GetSize() - first * SECTOR) });
        }
    }
    return partitions;
}

struct NVolume
{
    size_t number = 0; // of the partition
    NArchiveReaderPtr reader;
};

std::vector<NVolume> OpenVolumes(const NFileReaderPtr& disk, const NPartitions& partitions, const std::vector<const NArchiveFormat*>& formats)
{
    std::vector<NVolume> volumes;
    for(size_t index = 0; index < partitions.size(); index++)
    {
        const NFileReaderPtr view = std::make_shared<NFileReader>(disk, std::vector<NExtent>{ { partitions[index].offset, partitions[index].size } });
        const auto format = std::ranges::find_if(formats, [&view](const NArchiveFormat* candidate)
                                                 {
                                                     const bool isMatch = candidate->IsMatch(*view);
                                                     return isMatch;
                                                 });
        if(format != formats.end())
        {
            volumes.push_back({ index + 1, (*format)->Open(view) });
        }
    }
    return volumes;
}

}

QStringList NDmgFormat::GetSuffixes() const
{
    return { QStringLiteral("dmg") };
}

bool NDmgFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NDmgImage::IsMatch(file) || HasAppleMap(file) || NDmgCipher::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NDmgFormat::Open(const NFileReaderPtr& file) const
{
    // The image inside can also be a plain disk.
    const NFileReaderPtr plain = NDmgCipher::IsMatch(*file) ? NDmgCipher::Open(file) : file;
    NFileReaderPtr disk = plain;
    NPartitions partitions;
    if(NDmgImage::IsMatch(*plain))
    {
        const auto image = std::make_shared<NDmgImage>(plain);
        disk = NDmgImage::OpenDisk(image);
        partitions = image->GetPartitions();
    }
    else if(HasAppleMap(*plain))
    {
        partitions = ReadAppleMap(*plain);
    }
    else
    {
        NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(plain, std::nullopt);
        return reader;
    }

    // Disks for macOS often also have a small FAT partition for the firmware, which is of no interest.
    const NApfsFormat apfs;
    const NHfsFormat hfs;
    const NIsoFormat iso;
    const NFatFormat fat;
    std::vector<NVolume> volumes = OpenVolumes(disk, partitions, { &apfs, &hfs });
    if(volumes.empty())
    {
        volumes = OpenVolumes(disk, partitions, { &iso, &fat });
    }
    NArchiveReaderPtr result;
    if(volumes.size() == 1)
    {
        result = std::move(volumes.front().reader);
    }
    else if(!volumes.empty())
    {
        auto nested = std::make_unique<NNestedReader>();
        for(NVolume& volume : volumes)
        {
            nested->Add(std::move(volume.reader), [number = volume.number](const QString& path)
                        {
                            const QString newPath = QStringLiteral("partition-%1/%2").arg(number).arg(path);
                            return newPath;
                        });
        }
        result = std::move(nested);
    }
    else
    {
        // An unknown file system. The disk itself can still be of use.
        auto reader = std::make_unique<NPackedReader>();
        NArchiveEntry entry;
        entry.path = QFileInfo(file->GetPath()).completeBaseName() + QStringLiteral(".img");
        entry.size = static_cast<qint64>(disk->GetSize());
        reader->AddFile(std::move(entry), disk->GetSize(), std::nullopt, [disk]
                        {
                            NSourcePtr source = std::make_unique<NFileSource>(disk, 0, disk->GetSize());
                            return source;
                        });
        result = std::move(reader);
    }
    return result;
}

}
