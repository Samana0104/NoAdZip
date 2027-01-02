#include "NMfsBuilder.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NMacPack.h"
#include "NOldMacDisk.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SECTOR = static_cast<quint32>(NOldMacDisk::SECTOR_SIZE);
constexpr quint32 LIST_START = 4;   // sectors, after the header and the table of blocks
constexpr quint32 MAX_BLOCKS = 640; // that fit in this table
constexpr quint32 FIRST_BLOCK = 2;  // the number of the first block

struct NMacItem
{
    NMacPack::NSide side;
    QByteArray data;
};

[[nodiscard]] quint32 DivideUp(const quint64 value, const quint64 unit)
{
    return static_cast<quint32>((value + unit - 1) / unit);
}

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& builder)
{
    return QByteArray(reinterpret_cast<const char*>(builder.GetBytes().data()), static_cast<qsizetype>(builder.GetBytes().size()));
}

}

NMfsBuilder::NMfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : job(job)
    , input(input)
    , out(out)
{
}

void NMfsBuilder::Write()
{
    this->out.Write(Make());
}

QByteArray NMfsBuilder::Make() const
{
    constexpr quint64 MAX_DATA = 64 * 1024 * 1024;
    constexpr std::array<quint32, 2> FLOPPIES{ 800, 1600 }; // sectors
    constexpr quint64 ENTRY_SIZE = 51;
    constexpr quint8 IS_USED = 0x80;
    constexpr quint32 LAST_BLOCK = 1;
    const QList<NPackItem> files = this->job.GetFiles();
    const NMacPack pack(files, this->input);
    std::vector<NMacItem> items;
    quint64 total = 0;
    for(const NPackItem& file : files)
    {
        if(pack.IsSide(file))
        {
            continue;
        }
        if(total + file.size > MAX_DATA)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        items.push_back({ pack.Read(file), this->input.Read(file) });
        total += file.size + static_cast<quint64>(items.back().side.resource.size());
    }

    // The list of files. Entries do not go from one sector into the next.
    quint32 listSectors = 1;
    quint64 used = 0;
    for(const NMacItem& item : items)
    {
        const quint64 size = (ENTRY_SIZE + static_cast<quint64>(item.side.mac.name.size()) + 1) / 2 * 2;
        listSectors += used + size > SECTOR ? 1 : 0;
        used = used + size > SECTOR ? size : used + size;
    }
    listSectors = std::max(listSectors, 12U); // as on all disks
    const quint32 dataSector = LIST_START + listSectors;
    const auto countBlocks = [&items](const quint32 blockSize)
    {
        quint64 count = 0;
        for(const NMacItem& item : items)
        {
            count += DivideUp(static_cast<quint64>(item.data.size()), blockSize) + DivideUp(static_cast<quint64>(item.side.resource.size()), blockSize);
        }
        return count;
    };
    quint32 blockSize = 2 * SECTOR;
    while(countBlocks(blockSize) > MAX_BLOCKS)
    {
        blockSize += SECTOR;
    }
    const quint64 needed = dataSector + countBlocks(blockSize) * (blockSize / SECTOR);
    const auto floppy = std::ranges::find_if(FLOPPIES, [needed](const quint32 sectors)
                                             {
                                                 return sectors >= needed;
                                             });
    const quint64 sectorCount = floppy != FLOPPIES.end() ? *floppy : needed;
    const quint32 blockCount = static_cast<quint32>(std::min<quint64>((sectorCount - dataSector) / (blockSize / SECTOR), MAX_BLOCKS));

    std::vector<quint32> next(blockCount);
    QByteArray data;
    quint32 block = 0;
    const auto add = [&](const QByteArray& bytes)
    {
        const quint32 count = DivideUp(static_cast<quint64>(bytes.size()), blockSize);
        for(quint32 index = 0; index < count; index++)
        {
            next[block + index] = index + 1 == count ? LAST_BLOCK : FIRST_BLOCK + block + index + 1;
        }
        data += bytes.leftJustified(static_cast<qsizetype>(quint64{ count } * blockSize), '\0');
        const quint32 first = count == 0 ? 0 : FIRST_BLOCK + block;
        block += count;
        return static_cast<quint16>(first);
    };
    QByteArray list;
    quint32 number = 0;
    for(const NMacItem& item : items)
    {
        number++;
        const NMacFile& mac = item.side.mac;
        const quint32 dataSize = static_cast<quint32>(item.data.size());
        const quint32 resourceSize = static_cast<quint32>(item.side.resource.size());
        NByteBuilder entry;
        entry.AddU8(IS_USED);
        entry.AddU8(0);
        entry.AddBytes(mac.kind);
        entry.AddBe(mac.flags);
        entry.AddBytes(QByteArray(6, '\0')); // the place in the window
        entry.AddBe(number);
        entry.AddBe(add(item.data));
        entry.AddBe(dataSize);
        entry.AddBe(DivideUp(dataSize, blockSize) * blockSize);
        entry.AddBe(add(item.side.resource));
        entry.AddBe(resourceSize);
        entry.AddBe(DivideUp(resourceSize, blockSize) * blockSize);
        entry.AddBe(mac.created);
        entry.AddBe(mac.modified);
        entry.AddU8(static_cast<quint8>(mac.name.size()));
        entry.AddBytes(mac.name);
        entry.Pad(2);
        const qsizetype left = SECTOR - list.size() % SECTOR;
        if(static_cast<qsizetype>(entry.GetBytes().size()) > left)
        {
            list += QByteArray(left, '\0');
        }
        list += ToBytes(entry);
    }

    constexpr qsizetype MAX_TITLE = 27;
    const quint32 now = NMacFile::EncodeTime(QDateTime::currentDateTime());
    NByteBuilder header;
    header.AddBytes(QByteArray(static_cast<qsizetype>(NOldMacDisk::HEADER_OFFSET), '\0'));
    header.AddBe(NOldMacDisk::MFS_MARK);
    header.AddBe(now);
    header.AddBe(quint32{ 0 }); // the last backup
    header.AddBe(quint16{ 0 });
    header.AddBe(NPackField::Fit<quint16>(items.size()));
    header.AddBe(static_cast<quint16>(LIST_START));
    header.AddBe(NPackField::Fit<quint16>(listSectors));
    header.AddBe(static_cast<quint16>(blockCount));
    header.AddBe(blockSize);
    header.AddBe(blockSize); // to add at once
    header.AddBe(NPackField::Fit<quint16>(dataSector));
    header.AddBe(number + 1);
    header.AddBe(static_cast<quint16>(blockCount - block));
    const QByteArray title = QByteArrayLiteral("NoAdZip");
    header.AddU8(static_cast<quint8>(title.size()));
    header.AddBytes(title.leftJustified(MAX_TITLE, '\0'));
    // Items of 12 bits
    for(quint32 index = 0; index < blockCount; index += 2)
    {
        const quint32 second = index + 1 < blockCount ? next[index + 1] : 0;
        header.AddU8(static_cast<quint8>(next[index] >> 4));
        header.AddU8(static_cast<quint8>(next[index] << 4 | second >> 8));
        header.AddU8(static_cast<quint8>(second));
    }
    QByteArray disk = ToBytes(header).leftJustified(static_cast<qsizetype>(LIST_START * SECTOR), '\0');
    disk += list.leftJustified(static_cast<qsizetype>(listSectors * SECTOR), '\0');
    disk += data;
    disk = disk.leftJustified(static_cast<qsizetype>(sectorCount * SECTOR), '\0');
    return disk;
}

}
