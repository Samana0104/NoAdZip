#include "NVirtualDisk.h"

#include <QDir>
#include <QtEndian>

#include "NByteParser.h"
#include "NGamePack.h"
#include "NQcowImage.h"
#include "NVhdxImage.h"
#include "NVmdkImage.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = NVirtualDisk::SECTOR_SIZE;
constexpr quint64 PROBE_SIZE = 68;
constexpr QByteArrayView VDI_MARK{ "\x7F\x10\xDA\xBE" };
constexpr qsizetype VDI_MARK_OFFSET = 64;
constexpr QLatin1StringView VHD_MARK{ "conectix" };
constexpr quint64 VDI_ID_OFFSET = 392;
constexpr quint64 ID_SIZE = 16;

void CheckVhdSum(const QByteArray& bytes, qsizetype sumOffset)
{
    quint32 sum = 0;
    for(qsizetype index = 0; index < bytes.size(); index++)
    {
        const bool isSum = index >= sumOffset && index < sumOffset + static_cast<qsizetype>(sizeof(quint32));
        sum += isSum ? 0 : static_cast<quint8>(bytes[index]);
    }
    if(~sum != qFromBigEndian<quint32>(bytes.constData() + sumOffset))
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
}

[[nodiscard]] NDiskMap ReadVhd(const NFileReaderPtr& file, unsigned depth)
{
    enum class NKind : quint32
    {
        FIXED = 2,
        DYNAMIC = 3,
        DIFFERENCE = 4
    };
    constexpr qsizetype FOOTER_SUM = 64;
    constexpr quint64 HEADER_SIZE = 1024;
    constexpr qsizetype HEADER_SUM = 36;
    constexpr quint64 MAX_BLOCK_SIZE = 256 * 1024 * 1024;
    constexpr quint32 UNUSED = 0xFFFFFFFF;
    const quint64 end = file->GetSize() - SECTOR_SIZE;
    const QByteArray footer = file->ReadBlock(end, SECTOR_SIZE);
    CheckVhdSum(footer, FOOTER_SUM);
    NByteParser fields(footer);
    fields.Seek(16);
    const quint64 headerStart = fields.ReadBe64();
    fields.Seek(48);
    const quint64 size = fields.ReadBe64();
    fields.Skip(sizeof(quint32));
    const NKind kind = static_cast<NKind>(fields.ReadBe32());
    if(size == 0 || size % SECTOR_SIZE != 0)
    {
        ThrowDamaged();
    }
    NDiskMap map(file, size);
    if(kind == NKind::FIXED)
    {
        if(size > end)
        {
            ThrowDamaged();
        }
        map.AddData(0, size);
        return map;
    }
    if(kind != NKind::DYNAMIC && kind != NKind::DIFFERENCE)
    {
        ThrowUnsupported(QStringLiteral("VHD %1").arg(static_cast<quint32>(kind)));
    }

    const QByteArray header = file->ReadBlock(headerStart, HEADER_SIZE);
    CheckVhdSum(header, HEADER_SUM);
    if(!header.startsWith("cxsparse"))
    {
        ThrowDamaged();
    }
    NByteParser more(header);
    more.Seek(16);
    const quint64 tableStart = more.ReadBe64();
    more.Skip(sizeof(quint32));
    const quint64 tableCount = more.ReadBe32();
    const quint64 blockSize = more.ReadBe32();
    const quint64 blockCount = NVirtualDisk::CountBlocks(size, blockSize);
    if(blockCount > tableCount || blockSize > MAX_BLOCK_SIZE || tableStart > end || tableCount * sizeof(quint32) > end - tableStart)
    {
        ThrowDamaged();
    }
    if(kind == NKind::DIFFERENCE)
    {
        constexpr qsizetype NAME_OFFSET = 64;
        constexpr qsizetype NAME_SIZE = 512;
        QString name;
        for(qsizetype pos = NAME_OFFSET; pos < NAME_OFFSET + NAME_SIZE; pos += sizeof(char16_t))
        {
            const char16_t letter = qFromBigEndian<char16_t>(header.constData() + pos);
            if(letter == 0)
            {
                break;
            }
            name.append(QChar(letter));
        }
        map.SetBase(NVirtualDisk::OpenBase(*file, name, depth));
    }
    // In front of each block there is a bit for each of its sectors that tells whether it is in this file.
    const quint64 sectorCount = blockSize / SECTOR_SIZE;
    const quint64 bitsSize = (sectorCount / 8 + SECTOR_SIZE - 1) / SECTOR_SIZE * SECTOR_SIZE;
    NByteParser table(file->ReadBlock(tableStart, blockCount * sizeof(quint32)));
    for(quint64 block = 0; block < blockCount; block++)
    {
        const quint32 place = table.ReadBe32();
        const quint64 left = std::min(blockSize, map.Remaining());
        if(place == UNUSED)
        {
            map.AddBase(left);
            continue;
        }
        const quint64 start = place * SECTOR_SIZE;
        const QByteArray bits = file->ReadBlock(start, bitsSize);
        for(quint64 sector = 0; sector < left / SECTOR_SIZE; sector++)
        {
            if((static_cast<quint8>(bits[static_cast<qsizetype>(sector / 8)]) & (0x80 >> (sector % 8))) != 0)
            {
                map.AddData(start + bitsSize + sector * SECTOR_SIZE, SECTOR_SIZE);
            }
            else
            {
                map.AddBase(SECTOR_SIZE);
            }
        }
    }
    return map;
}

// These images only know the number of the one below them, which is in the same folder or in the one above it.
[[nodiscard]] NFileReaderPtr OpenVdiBase(const NFileReader& file, const QByteArray& id, unsigned depth)
{
    constexpr qsizetype MAX_FILES = 1000;
    const QDir folder = QFileInfo(file.GetPath()).dir();
    for(const QDir& place : { folder, QDir(folder.filePath(QStringLiteral(".."))) })
    {
        const QStringList names = place.entryList({ QStringLiteral("*.vdi") }, QDir::Files);
        for(const QString& name : names.first(std::min(names.size(), MAX_FILES)))
        {
            QFile other(place.filePath(name));
            if(other.open(QIODevice::ReadOnly) && other.seek(VDI_ID_OFFSET) && other.read(ID_SIZE) == id)
            {
                const auto base = std::make_shared<NFileReader>(place.filePath(name));
                NFileReaderPtr disk = NVirtualDisk::Read(base, depth + 1).MakeDisk();
                return disk;
            }
        }
    }
    throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("*.vdi"));
}

[[nodiscard]] NDiskMap ReadVdi(const NFileReaderPtr& file, unsigned depth)
{
    enum class NKind : quint32
    {
        DYNAMIC = 1,
        FIXED = 2,
        DIFFERENCE = 4
    };
    constexpr quint64 HEADER_SIZE = 456;
    constexpr quint64 VERSION_OFFSET = 68;
    constexpr quint32 VERSION = 0x00010001;
    constexpr quint64 PLACES_OFFSET = 340;
    constexpr quint64 SIZE_OFFSET = 368;
    constexpr quint64 BASE_ID_OFFSET = 424;
    constexpr quint32 UNUSED = 0xFFFFFFFF;
    constexpr quint32 ZEROS = 0xFFFFFFFE;
    const QByteArray bytes = file->ReadBlock(0, HEADER_SIZE);
    NByteParser header(bytes);
    header.Seek(VERSION_OFFSET);
    const quint32 version = header.ReadLe32();
    header.Skip(sizeof(quint32));
    const NKind kind = static_cast<NKind>(header.ReadLe32());
    if(version != VERSION || (kind != NKind::DYNAMIC && kind != NKind::FIXED && kind != NKind::DIFFERENCE))
    {
        ThrowUnsupported(QStringLiteral("VDI %1, %2").arg(version, 0, 16).arg(static_cast<quint32>(kind)));
    }
    header.Seek(PLACES_OFFSET);
    const quint64 tableStart = header.ReadLe32();
    const quint64 dataStart = header.ReadLe32();
    header.Seek(SIZE_OFFSET);
    const quint64 size = header.ReadLe64();
    const quint64 blockSize = header.ReadLe32();
    const quint64 extraSize = header.ReadLe32();
    const quint64 blockCount = NVirtualDisk::CountBlocks(size, blockSize);
    if(header.ReadLe32() != blockCount)
    {
        ThrowDamaged();
    }
    NDiskMap map(file, size);
    if(kind == NKind::DIFFERENCE)
    {
        map.SetBase(OpenVdiBase(*file, bytes.sliced(BASE_ID_OFFSET, ID_SIZE), depth));
    }
    NByteParser table(file->ReadBlock(tableStart, blockCount * sizeof(quint32)));
    for(quint64 block = 0; block < blockCount; block++)
    {
        const quint32 place = table.ReadLe32();
        const quint64 left = std::min(blockSize, map.Remaining());
        if(place == UNUSED)
        {
            map.AddBase(left);
        }
        else if(place == ZEROS)
        {
            map.AddFill(left);
        }
        else
        {
            map.AddData(dataStart + place * (blockSize + extraSize) + extraSize, left);
        }
    }
    return map;
}

[[nodiscard]] bool IsVdi(const QByteArray& head)
{
    return head.size() == static_cast<qsizetype>(PROBE_SIZE) && head.sliced(VDI_MARK_OFFSET) == VDI_MARK;
}

[[nodiscard]] bool IsVhd(const NFileReader& file)
{
    return file.GetSize() > SECTOR_SIZE && file.Peek(file.GetSize() - SECTOR_SIZE, static_cast<size_t>(VHD_MARK.size())) == VHD_MARK;
}

}

bool NVirtualDisk::IsMatch(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, PROBE_SIZE);
    const bool isMatch = NQcowImage::IsMatch(head) || NVmdkImage::IsMatch(head) || NVhdxImage::IsMatch(head) || IsVdi(head) || IsVhd(file);
    return isMatch;
}

NDiskMap NVirtualDisk::Read(const NFileReaderPtr& file, unsigned depth)
{
    constexpr unsigned MAX_DEPTH = 64;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const QByteArray head = file->Peek(0, PROBE_SIZE);
    std::optional<NDiskMap> map;
    if(NQcowImage::IsMatch(head))
    {
        map = NQcowImage::Read(file, depth);
    }
    else if(NVmdkImage::IsMatch(head))
    {
        map = NVmdkImage::Read(file, depth);
    }
    else if(NVhdxImage::IsMatch(head))
    {
        map = NVhdxImage::Read(file, depth);
    }
    else if(IsVdi(head))
    {
        map = ReadVdi(file, depth);
    }
    else
    {
        map = ReadVhd(file, depth);
    }
    return std::move(*map);
}

NFileReaderPtr NVirtualDisk::OpenBase(const NFileReader& file, const QString& name, unsigned depth)
{
    const QString path = NGamePack::GetNeighbor(file, name);
    if(name.isEmpty() || !QFileInfo(path).isFile())
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QFileInfo(path).fileName());
    }
    NFileReaderPtr disk = std::make_shared<NFileReader>(path);
    if(IsMatch(*disk)) // Others are plain disks.
    {
        disk = Read(disk, depth + 1).MakeDisk();
    }
    return disk;
}

quint64 NVirtualDisk::CountBlocks(quint64 size, quint64 blockSize)
{
    constexpr quint64 MAX_BLOCKS = 64 * 1024 * 1024;
    if(size == 0 || blockSize < SECTOR_SIZE || !std::has_single_bit(blockSize))
    {
        ThrowDamaged();
    }
    const quint64 count = (size - 1) / blockSize + 1;
    if(count > MAX_BLOCKS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return count;
}

}
