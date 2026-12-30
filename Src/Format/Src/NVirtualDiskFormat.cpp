#include "NVirtualDiskFormat.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NDiskMap.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR = 512;
constexpr quint64 MAX_BLOCKS = 16 * 1024 * 1024;
constexpr quint64 MAX_TABLE_BYTES = 64 * 1024 * 1024;

quint64 SectorOffset(quint64 sector)
{
    if(sector > std::numeric_limits<quint64>::max() / SECTOR)
    {
        ThrowDamaged();
    }
    return sector * SECTOR;
}

quint64 CountBlocks(quint64 size, quint64 unit)
{
    if(!size || unit < SECTOR || !std::has_single_bit(unit))
    {
        ThrowDamaged();
    }
    const quint64 count = (size - 1) / unit + 1;
    if(count > MAX_BLOCKS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return count;
}

void CheckVhdHeader(const QByteArray& bytes, int field)
{
    quint32 sum = 0;
    for(qsizetype i = 0; i < bytes.size(); ++i)
    {
        if(i < field || i >= field + 4)
        {
            sum += static_cast<quint8>(bytes.at(i));
        }
    }
    if(~sum != qFromBigEndian<quint32>(bytes.constData() + field))
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
}

NDiskMap ReadVhd(const NFileReaderPtr& file)
{
    const quint64 end = file->GetSize() - SECTOR;
    const QByteArray footer = file->ReadBlock(end, SECTOR);
    CheckVhdHeader(footer, 64);
    NByteParser fields(footer);
    fields.Seek(16);
    const quint64 headerPos = fields.ReadBe64();
    fields.Seek(48);
    const quint64 size = fields.ReadBe64();
    fields.Skip(4);
    const quint32 type = fields.ReadBe32();
    NDiskMap map(file, size);
    if(size % SECTOR || !size)
    {
        ThrowDamaged();
    }
    if(type == 2)
    {
        if(end != size)
        {
            ThrowDamaged();
        }
        map.AddData(0, size);
        return map;
    }
    if(type != 3)
    {
        ThrowUnsupported(QStringLiteral("VHD differencing"));
    }

    const QByteArray header = file->ReadBlock(headerPos, 1024);
    CheckVhdHeader(header, 36);
    if(!header.startsWith("cxsparse"))
    {
        ThrowDamaged();
    }
    NByteParser dynamic(header);
    dynamic.Seek(16);
    const quint64 table = dynamic.ReadBe64();
    dynamic.Skip(4);
    const quint64 entries = dynamic.ReadBe32();
    const quint64 unit = dynamic.ReadBe32();
    const quint64 count = CountBlocks(size, unit);
    if(count > entries || unit > 32 * 1024 * 1024 || table < headerPos + 1024 || table > end || entries * 4 > end - table)
    {
        ThrowDamaged();
    }
    const quint64 bitmapSize = ((unit / SECTOR + 4095) / 4096) * SECTOR;
    NByteParser bat(file->ReadBlock(table, count * 4));
    for(quint64 i = 0; i < count; ++i)
    {
        const quint32 sector = bat.ReadBe32();
        const quint64 bytes = std::min(unit, map.Remaining());
        if(sector == 0xFFFFFFFF)
        {
            map.AddFill(bytes);
            continue;
        }
        const quint64 pos = SectorOffset(sector);
        if(pos < table + entries * 4 || pos > end || bitmapSize + unit > end - pos)
        {
            ThrowDamaged();
        }
        const QByteArray bitmap = file->ReadBlock(pos, bitmapSize);
        for(quint64 bit = 0; bit < bytes / SECTOR; ++bit)
        {
            if(bitmap.at(bit / 8) & (0x80 >> (bit % 8)))
            {
                map.AddData(pos + bitmapSize + bit * SECTOR, SECTOR);
            }
            else
            {
                map.AddFill(SECTOR);
            }
        }
    }
    return map;
}

NDiskMap ReadVdi(const NFileReaderPtr& file)
{
    NByteParser header(file->ReadBlock(0, 392));
    header.Seek(68);
    if(header.ReadLe32() != 0x00010001 || header.ReadLe32() < 320)
    {
        ThrowUnsupported(QStringLiteral("VDI version"));
    }
    const quint32 type = header.ReadLe32();
    if(type != 1 && type != 2)
    {
        ThrowUnsupported(QStringLiteral("VDI differencing"));
    }
    header.Seek(340);
    const quint64 table = header.ReadLe32();
    const quint64 base = header.ReadLe32();
    header.Seek(368);
    const quint64 size = header.ReadLe64();
    const quint64 unit = header.ReadLe32();
    const quint64 extra = header.ReadLe32();
    const quint64 count = CountBlocks(size, unit);
    const quint64 total = header.ReadLe32();
    const quint64 used = header.ReadLe32();
    if(total != count || used > total || table < 392 || base < table + total * 4 || base > file->GetSize())
    {
        ThrowDamaged();
    }
    NDiskMap map(file, size);
    NByteParser blocks(file->ReadBlock(table, count * 4));
    for(quint64 i = 0; i < count; ++i)
    {
        const quint32 index = blocks.ReadLe32();
        const quint64 bytes = std::min(unit, map.Remaining());
        if(index >= 0xFFFFFFFE)
        {
            map.AddFill(bytes);
        }
        else if(index < used)
        {
            map.AddData(base + index * (unit + extra) + extra, bytes);
        }
        else
        {
            ThrowDamaged();
        }
    }
    return map;
}

// Both QCOW2 and monolithic sparse VMDK have a directory of mapping tables.
// Entirely unallocated tables produce zeros without allocating any memory per sector.
template <typename ReadPointer>
void MapTables(const NFileReader& file, NDiskMap& map, quint64 unit, quint64 perTable, quint64 width, NByteParser& directory, ReadPointer read)
{
    if(!perTable || perTable > MAX_TABLE_BYTES / width)
    {
        ThrowDamaged();
    }
    const quint64 count = CountBlocks(map.Remaining(), unit);
    for(quint64 index = 0; index < count; index += perTable)
    {
        const quint64 table = read(directory, true);
        const quint64 items = std::min(perTable, count - index);
        if(!table)
        {
            map.AddFill(std::min(map.Remaining(), unit * items));
            continue;
        }
        NByteParser blocks(file.ReadBlock(table, width * items));
        for(quint64 i = 0; i < items; ++i)
        {
            const quint64 offset = read(blocks, false);
            const quint64 bytes = std::min(unit, map.Remaining());
            if(offset)
            {
                map.AddData(offset, bytes);
            }
            else
            {
                map.AddFill(bytes);
            }
        }
    }
}

NDiskMap ReadQcow(const NFileReaderPtr& file)
{
    NByteParser header(file->ReadBlock(0, 72));
    header.Skip(4);
    const quint32 version = header.ReadBe32();
    if((version != 2 && version != 3) || header.ReadBe64() || header.ReadBe32())
    {
        ThrowUnsupported(QStringLiteral("QCOW2 version/backing file"));
    }
    const quint32 bits = header.ReadBe32();
    const quint64 size = header.ReadBe64();
    if(bits < 9 || bits > 21)
    {
        ThrowDamaged();
    }
    const quint64 unit = 1ULL << bits;
    if(header.ReadBe32() || (version == 3 && NByteParser(file->ReadBlock(72, 8)).ReadBe64()))
    {
        ThrowUnsupported(QStringLiteral("QCOW2 encryption/incompatible features"));
    }
    const quint64 entries = header.ReadBe32();
    const quint64 base = header.ReadBe64();
    const quint64 perTable = unit / 8;
    const quint64 tables = (CountBlocks(size, unit) + perTable - 1) / perTable;
    if(entries < tables || !base || base % unit)
    {
        ThrowDamaged();
    }
    NDiskMap map(file, size);
    NByteParser directory(file->ReadBlock(base, tables * 8));
    MapTables(*file, map, unit, perTable, 8, directory, [unit, version](NByteParser& parser, bool isTable) -> quint64
              {
                  constexpr quint64 OFFSET_MASK = 0x00FFFFFFFFFFFE00ULL;
                  const quint64 entry = parser.ReadBe64();
                  if(entry & (1ULL << 62))
                  {
                      ThrowUnsupported(QStringLiteral("QCOW2 compressed cluster"));
                  }
                  const quint64 offset = entry & OFFSET_MASK;
                  if(offset % unit || (entry & 0x3F000000000001FEULL) || ((entry & 1) && (isTable || version == 2)))
                  {
                      ThrowDamaged();
                  }
                  return entry & 1 ? 0 : offset;
              });
    return map;
}

NDiskMap ReadVmdk(const NFileReaderPtr& file)
{
    NByteParser header(file->ReadBlock(0, SECTOR));
    header.Skip(4);
    const quint32 version = header.ReadLe32();
    const quint32 flags = header.ReadLe32();
    if(!version || version > 3 || (flags & ~7U))
    {
        ThrowUnsupported(QStringLiteral("VMDK flags"));
    }
    const quint64 size = SectorOffset(header.ReadLe64());
    const quint64 unit = SectorOffset(header.ReadLe64());
    const quint64 textPos = SectorOffset(header.ReadLe64());
    const quint64 textSize = SectorOffset(header.ReadLe64());
    const quint64 perTable = header.ReadLe32();
    header.Skip(8);
    const quint64 base = SectorOffset(header.ReadLe64());
    const quint64 data = SectorOffset(header.ReadLe64());
    if(!textSize || textSize > 1024 * 1024 || !perTable || !base || !data || data > file->GetSize())
    {
        ThrowDamaged();
    }
    const QByteArray descriptor = file->ReadBlock(textPos, textSize);
    if(!descriptor.contains("createType=\"monolithicSparse\"") || !descriptor.contains("parentCID=ffffffff") || descriptor.contains("parentFileNameHint"))
    {
        ThrowUnsupported(QStringLiteral("VMDK split/parent"));
    }
    const quint64 tables = (CountBlocks(size, unit) + perTable - 1) / perTable;
    NDiskMap map(file, size);
    NByteParser directory(file->ReadBlock(base, tables * 4));
    MapTables(*file, map, unit, perTable, 4, directory, [flags, data](NByteParser& parser, bool isTable) -> quint64
              {
                  const quint32 sector = parser.ReadLe32();
                  if(!isTable && sector == 1 && (flags & 4))
                  {
                      return 0;
                  }
                  const quint64 pos = SectorOffset(sector);
                  if(!isTable && pos && pos < data)
                  {
                      ThrowDamaged();
                  }
                  return pos;
              });
    return map;
}

}

QStringList NVirtualDiskFormat::GetSuffixes() const
{
    return { QStringLiteral("vhd"), QStringLiteral("vdi"), QStringLiteral("qcow2"), QStringLiteral("vmdk") };
}

bool NVirtualDiskFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, 68);
    const bool match = head.startsWith("QFI\xFB") || head.startsWith("KDMV") ||
                       (head.size() == 68 && head.endsWith("\x7F\x10\xDA\xBE")) ||
                       (file.GetSize() >= SECTOR && file.Peek(file.GetSize() - SECTOR, 8) == "conectix");
    return match;
}

NArchiveReaderPtr NVirtualDiskFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray head = file->Peek(0, 68);
    NDiskMap map = head.startsWith("QFI\xFB") ? ReadQcow(file)
                   : head.startsWith("KDMV") ? ReadVmdk(file)
                   : head.endsWith("\x7F\x10\xDA\xBE") ? ReadVdi(file)
                   : ReadVhd(file);
    NArchiveReaderPtr reader = map.Finish();
    return reader;
}

}
