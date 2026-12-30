#include "NPartitionFormat.h"

#include <QSet>

#include "NByteParser.h"
#include "NCrc32.h"
#include "NFatParser.h"
#include "NFileSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR = 512;
constexpr quint64 TABLE_OFFSET = 446;
constexpr quint8 PROTECTIVE = 0xEE;

struct NPartition
{
    int number;
    quint64 first;
    quint64 last;
};

std::vector<NPartition> ReadMbr(const NFileReader& file, bool& isGpt)
{
    std::vector<NPartition> parts;
    if(file.GetSize() < 2 * SECTOR || file.GetSize() % SECTOR != 0)
    {
        return parts;
    }
    const QByteArray sector = file.Peek(0, SECTOR);
    if(!sector.endsWith("\x55\xAA"))
    {
        return parts;
    }
    NByteParser table(sector);
    table.Seek(TABLE_OFFSET);
    for(int i = 1; i <= 4; ++i)
    {
        const quint8 boot = table.ReadU8();
        table.Skip(3);
        const quint8 kind = table.ReadU8();
        table.Skip(3);
        const quint64 first = table.ReadLe32();
        const quint64 count = table.ReadLe32();
        if(boot != 0 && boot != 0x80)
        {
            return {};
        }
        if(kind == PROTECTIVE && first == 1)
        {
            isGpt = file.Peek(SECTOR, 8) == "EFI PART";
            return {};
        }
        if(!kind && !first && !count)
        {
            continue;
        }
        if(!kind || !first || !count || first + count > file.GetSize() / SECTOR)
        {
            return {};
        }
        parts.push_back({ i, first, first + count - 1 });
    }
    return parts;
}

void Check(const QByteArray& data, quint32 expected)
{
    const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    if(crc != expected)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
}

std::vector<NPartition> ReadGpt(const NFileReader& file)
{
    QByteArray block = file.ReadBlock(SECTOR, SECTOR);
    NByteParser header(block);
    header.Seek(12);
    const quint32 length = header.ReadLe32();
    const quint32 checksum = header.ReadLe32();
    if(length < 92 || length > SECTOR)
    {
        ThrowDamaged();
    }
    block.replace(16, 4, QByteArray(4, '\0'));
    Check(block.first(length), checksum);
    header.Seek(24);
    if(header.ReadLe64() != 1)
    {
        ThrowDamaged();
    }
    header.Skip(8);
    const quint64 firstUsable = header.ReadLe64();
    const quint64 lastUsable = header.ReadLe64();
    header.Seek(72);
    const quint64 start = header.ReadLe64();
    const quint64 count = header.ReadLe32();
    const quint64 size = header.ReadLe32();
    const quint32 tableCrc = header.ReadLe32();
    if(start < 2 || start >= firstUsable || firstUsable > lastUsable || lastUsable >= file.GetSize() / SECTOR ||
       !count || count > 16384 || size < 128 || size > 1024 || !std::has_single_bit(size) || count * size > (firstUsable - start) * SECTOR)
    {
        ThrowDamaged();
    }

    const QByteArray data = file.ReadBlock(start * SECTOR, count * size);
    Check(data, tableCrc);
    NByteParser table(data);
    std::vector<NPartition> parts;
    const QByteArray zero(16, '\0');
    for(quint64 index = 0; index < count; ++index)
    {
        table.Seek(index * size);
        if(table.ReadBytes(16) == zero)
        {
            continue;
        }
        table.Skip(16);
        const quint64 first = table.ReadLe64();
        const quint64 last = table.ReadLe64();
        if(first < firstUsable || last > lastUsable || last < first)
        {
            ThrowDamaged();
        }
        parts.push_back({ static_cast<int>(index + 1), first, last });
    }
    return parts;
}

}

QStringList NPartitionFormat::GetSuffixes() const
{
    return { QStringLiteral("mbr"), QStringLiteral("gpt"), QStringLiteral("wic"), QStringLiteral("img"), QStringLiteral("raw") };
}

bool NPartitionFormat::IsMatch(const NFileReader& file) const
{
    bool isGpt = false;
    auto parts = ReadMbr(file, isGpt);
    if(!isGpt && parts.empty())
    {
        return false;
    }
    // Preserve direct FAT browsing. If there are other partitions, expose all of them.
    const auto fat = NFatParser::FindAll(file);
    if(fat.empty())
    {
        return true;
    }
    if(fat.front() == 0)
    {
        return false;
    }
    if(isGpt)
    {
        parts = ReadGpt(file);
    }
    const QSet<quint64> starts(fat.begin(), fat.end());
    const bool mixed = std::ranges::any_of(parts, [&starts](const NPartition& part)
                                           {
                                               return !starts.contains(part.first * SECTOR);
                                           });
    return mixed;
}

NArchiveReaderPtr NPartitionFormat::Open(const NFileReaderPtr& file) const
{
    bool isGpt = false;
    auto parts = ReadMbr(*file, isGpt);
    if(isGpt)
    {
        parts = ReadGpt(*file);
    }
    std::ranges::sort(parts, {}, &NPartition::first);
    auto reader = std::make_unique<NPackedReader>();
    quint64 previous = 0;
    for(const auto& part : parts)
    {
        if(part.first <= previous)
        {
            ThrowDamaged();
        }
        previous = part.last;
        const quint64 size = (part.last - part.first + 1) * SECTOR;
        NArchiveEntry entry;
        entry.path = QStringLiteral("partition-%1.img").arg(part.number);
        entry.size = static_cast<qint64>(size);
        reader->AddFile(std::move(entry), size, std::nullopt, [file, offset = part.first * SECTOR, size]
                        {
                            auto source = std::make_unique<NFileSource>(file, offset, size);
                            return source;
                        });
    }
    return reader;
}

}
