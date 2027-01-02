#include "NWrappedDisk.h"

#include "NArchiveError.h"
#include "NBitlockerDisk.h"
#include "NByteParser.h"
#include "NLuksDisk.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 RAID_MAGIC = 0xA92B4EFC;
constexpr std::array<quint64, 2> RAID_PLACES{ 0, 4096 }; // Other versions have their head at the end, so that the data is found without it.
constexpr quint64 RAID_HEAD_SIZE = 256;

// Returns nothing if the partition is no part of a RAID.
std::optional<NByteParser> FindRaid(const NFileReader& file)
{
    for(const quint64 place : RAID_PLACES)
    {
        const QByteArray bytes = file.Peek(place, RAID_HEAD_SIZE);
        NByteParser head(bytes);
        if(bytes.size() == static_cast<qsizetype>(RAID_HEAD_SIZE) && head.ReadLe32() == RAID_MAGIC && head.ReadLe32() == 1)
        {
            return head;
        }
    }
    return std::nullopt;
}

NFileReaderPtr OpenRaid(const NFileReaderPtr& file, NByteParser head)
{
    constexpr quint64 SECTOR = 512;
    constexpr quint64 LEVEL_PLACE = 72;
    constexpr quint64 COUNT_PLACE = 92;
    constexpr quint64 DATA_PLACE = 128;
    constexpr quint32 MIRROR = 1;
    head.Seek(LEVEL_PLACE);
    const quint32 level = head.ReadLe32();
    head.Seek(COUNT_PLACE);
    const quint32 count = head.ReadLe32();
    head.Seek(DATA_PLACE);
    const quint64 start = head.ReadLe64();
    const quint64 size = head.ReadLe64();
    if(level != MIRROR && count != 1)
    {
        ThrowUnsupported(QStringLiteral("RAID %1").arg(static_cast<qint32>(level)));
    }
    const quint64 sectors = file->GetSize() / SECTOR;
    if(start >= sectors)
    {
        ThrowDamaged();
    }
    NFileReaderPtr plain = std::make_shared<NFileReader>(file, std::vector<NExtent>{ { start * SECTOR, std::min(size, sectors - start) * SECTOR } });
    return plain;
}

}

bool NWrappedDisk::IsMatch(const NFileReader& file)
{
    const bool isMatch = NLuksDisk::IsMatch(file) || NBitlockerDisk::IsMatch(file) || FindRaid(file).has_value();
    return isMatch;
}

NFileReaderPtr NWrappedDisk::Open(const NFileReaderPtr& file)
{
    constexpr int MAX_LAYERS = 4;
    NFileReaderPtr current = file;
    for(int layer = 0; layer < MAX_LAYERS && IsMatch(*current); layer++)
    {
        const std::optional<NByteParser> raid = FindRaid(*current);
        if(NLuksDisk::IsMatch(*current))
        {
            current = NLuksDisk::Open(current);
        }
        else if(NBitlockerDisk::IsMatch(*current))
        {
            current = NBitlockerDisk::Open(current);
        }
        else if(raid)
        {
            current = OpenRaid(current, *raid);
        }
    }
    return current;
}

}
