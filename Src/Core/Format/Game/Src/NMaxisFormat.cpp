#include "NMaxisFormat.h"

#include "NFileSource.h"
#include "NGamePack.h"
#include "NProgramFile.h"
#include "NRefPackBlock.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 96;
constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024; // of files that are unpacked in memory

enum class NMethod : quint16
{
    STORED = 0,
    ZLIB = 0x5A42,
    REMOVED = 0xFFE0,
    REF_PACK_PARTS = 0xFFFE,
    REF_PACK = 0xFFFF
};

struct NItem
{
    quint32 type = 0;
    quint32 group = 0;
    quint64 number = 0;
    NExtent data;
    quint64 size = 0;
    NMethod method = NMethod::STORED;
};

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

[[nodiscard]] QByteArray UnpackRefPack(const QByteArray& packed)
{
    const std::vector<quint8> made = NRefPackBlock::Unpack(ToSpan(packed), MAX_SIZE);
    return { reinterpret_cast<const char*>(made.data()), static_cast<qsizetype>(made.size()) };
}

// The older packs: the size in front of a packed file is the only sign.
[[nodiscard]] std::vector<NItem> ReadOldList(const NFileReader& file, NByteParser& head)
{
    constexpr quint64 COUNT_OFFSET = 36;
    constexpr quint64 ITEM_SIZE = 20;
    constexpr quint64 LONG_ITEM_SIZE = 24;
    constexpr quint64 START_SIZE = 9;
    head.Seek(COUNT_OFFSET);
    const quint32 count = head.ReadLe32();
    const quint32 start = head.ReadLe32();
    const quint32 size = head.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, size);
    const bool isLong = size == count * LONG_ITEM_SIZE;
    NByteParser list(file.ReadBlock(start, size));
    std::vector<NItem> items(count);
    for(NItem& item : items)
    {
        item.type = list.ReadLe32();
        item.group = list.ReadLe32();
        item.number = list.ReadLe32();
        item.number |= isLong ? quint64{ list.ReadLe32() } << 32 : 0;
        item.data.offset = list.ReadLe32();
        item.data.size = list.ReadLe32();
        item.size = item.data.size;
        const QByteArray bytes = file.Peek(item.data.offset, START_SIZE);
        if(item.data.size > START_SIZE && NRefPackBlock::IsPacked(ToSpan(bytes).subspan(std::min<size_t>(sizeof(quint32), static_cast<size_t>(bytes.size())))) && NByteParser(bytes).ReadLe32() == item.data.size)
        {
            item.method = NMethod::REF_PACK;
            item.data = { item.data.offset + sizeof(quint32), item.data.size - sizeof(quint32) };
            NByteParser sizes(bytes.sliced(sizeof(quint32) + 2));
            item.size = quint64{ sizes.ReadU8() } << 16 | sizes.ReadBe16();
        }
    }
    return items;
}

[[nodiscard]] std::vector<NItem> ReadNewList(const NFileReader& file, NByteParser& head)
{
    constexpr quint64 COUNT_OFFSET = 36;
    constexpr quint64 SIZE_OFFSET = 44;
    constexpr quint64 PLACE_OFFSET = 64;
    constexpr quint64 ITEM_SIZE = 20; // without the numbers that are the same everywhere
    constexpr quint32 HAS_METHOD = 0x80000000;
    head.Seek(COUNT_OFFSET);
    const quint32 count = head.ReadLe32();
    const quint64 oldPlace = head.ReadLe32();
    head.Seek(SIZE_OFFSET);
    const quint32 size = head.ReadLe32();
    head.Seek(PLACE_OFFSET);
    const quint64 place = head.ReadLe64();
    NGamePack::CheckCount(count, ITEM_SIZE, size);
    std::vector<NItem> items(count);
    if(count == 0)
    {
        return items;
    }
    NByteParser list(file.ReadBlock(place == 0 ? oldPlace : place, size));
    const quint32 fields = list.ReadLe32();
    std::array<std::optional<quint32>, 3> common; // type, group, and the upper half of the number
    for(size_t index = 0; index < common.size(); index++)
    {
        if((fields >> index & 1) != 0)
        {
            common[index] = list.ReadLe32();
        }
    }
    for(NItem& item : items)
    {
        item.type = common[0] ? *common[0] : list.ReadLe32();
        item.group = common[1] ? *common[1] : list.ReadLe32();
        item.number = quint64{ common[2] ? *common[2] : list.ReadLe32() } << 32;
        item.number |= list.ReadLe32();
        item.data.offset = list.ReadLe32();
        const quint32 packedSize = list.ReadLe32();
        item.data.size = packedSize & ~HAS_METHOD;
        item.size = list.ReadLe32();
        if((packedSize & HAS_METHOD) != 0)
        {
            item.method = static_cast<NMethod>(list.ReadLe16());
            list.Skip(sizeof(quint16));
        }
    }
    return items;
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, const NItem& item)
{
    if(item.method == NMethod::REMOVED)
    {
        return;
    }
    if(item.data.offset > file->GetSize() || item.data.size > file->GetSize() - item.data.offset)
    {
        ThrowDamaged();
    }
    const QString suffix = item.method == NMethod::STORED ? NProgramFile::GuessSuffix(*file, item.data) : QStringLiteral("bin");
    const QString path = QStringLiteral("%1/%2-%3.%4").arg(item.type, 8, 16, QLatin1Char('0')).arg(item.group, 8, 16, QLatin1Char('0')).arg(item.number, 16, 16, QLatin1Char('0')).arg(suffix);
    switch(item.method)
    {
    case NMethod::STORED:
        NGamePack::AddStored(reader, file, path, item.data);
        break;
    case NMethod::REF_PACK:
    case NMethod::REF_PACK_PARTS:
        if(item.data.size > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        NGamePack::AddMade(reader, path, static_cast<qint64>(item.size), [file, data = item.data]
                           {
                               const QByteArray plain = UnpackRefPack(file->ReadBlock(data.offset, data.size));
                               return plain;
                           });
        break;
    case NMethod::ZLIB:
    {
        NArchiveEntry entry;
        entry.path = path;
        entry.size = static_cast<qint64>(item.size);
        reader.AddFile(std::move(entry), item.size, std::nullopt, [file, data = item.data]
                       {
                           NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NFileSource>(file, data.offset, data.size));
                           return source;
                       });
        break;
    }
    default:
        ThrowUnsupported(QStringLiteral("DBPF %1").arg(static_cast<int>(item.method), 0, 16));
    }
}

}

QStringList NMaxisFormat::GetSuffixes() const
{
    return { QStringLiteral("package"), QStringLiteral("dbpf") };
}

bool NMaxisFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.GetSize() >= HEAD_SIZE && file.Peek(0, 4) == "DBPF";
    return isMatch;
}

NArchiveReaderPtr NMaxisFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint32 NEWEST = 2;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Skip(4);
    const quint32 version = head.ReadLe32();
    if(version == 0 || version > NEWEST)
    {
        ThrowUnsupported(QStringLiteral("DBPF %1").arg(version));
    }
    const std::vector<NItem> items = version == 1 ? ReadOldList(*file, head) : ReadNewList(*file, head);
    auto reader = std::make_unique<NPackedReader>();
    for(const NItem& item : items)
    {
        AddItem(*reader, file, item);
    }
    return reader;
}

}
