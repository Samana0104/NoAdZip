#include "NPsarcFormat.h"

#include "NBlockSource.h"
#include "NFeedbackSource.h"
#include "NGamePack.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 32;
constexpr quint32 MIN_ITEM_SIZE = 30;
constexpr quint32 IS_ENCRYPTED = 4;
constexpr QLatin1StringView KEY_NAME{ "psarc" };

// All files are cut into blocks. One table has the sizes of all of them.
struct NPack
{
    NFileReaderPtr file;
    quint64 blockSize = 0;
    bool isLzma = false;
    std::vector<quint32> sizes; // 0 for a whole block that is not packed
};
using NPackPtr = std::shared_ptr<const NPack>;

struct NItem
{
    quint64 firstBlock = 0;
    quint64 size = 0;
    quint64 offset = 0;
};

[[nodiscard]] quint64 ReadLong(NByteParser& parser)
{
    const quint64 high = parser.ReadU8();
    const quint64 number = high << 32 | parser.ReadBe32();
    return number;
}

[[nodiscard]] std::vector<quint8> Unpack(const QByteArray& stored, size_t size, bool isLzma)
{
    std::vector<quint8> block(stored.begin(), stored.end());
    if(block.size() == size)
    {
        return block;
    }
    block.resize(size);
    if(isLzma)
    {
        constexpr quint64 LZMA_HEADER_SIZE = 13;
        NByteParser header(stored);
        const NLzmaProps props = NLzmaProps::FromByte(header.ReadU8());
        const quint32 dictionarySize = header.ReadLe32();
        header.Seek(LZMA_HEADER_SIZE);
        NLzmaDecoder(MakeInput(std::make_unique<NMemorySource>(header.ReadBytes(header.GetLeft()))), props, std::max(NLzmaDecoder::MIN_DICTIONARY_SIZE, std::min(dictionarySize, static_cast<quint32>(size))), size).ReadExact(block.data(), size);
    }
    else
    {
        NGamePack::OpenZlib(std::make_unique<NMemorySource>(stored))->ReadExact(block.data(), size);
    }
    return block;
}

[[nodiscard]] NSourcePtr OpenItem(const NPackPtr& pack, const NItem& item)
{
    const quint64 blockCount = item.size / pack->blockSize + (item.size % pack->blockSize != 0 ? 1 : 0);
    if(item.firstBlock > pack->sizes.size() || blockCount > pack->sizes.size() - item.firstBlock)
    {
        ThrowDamaged();
    }
    const auto next = [pack, item, index = quint64{ 0 }, blockCount, offset = item.offset]() mutable
    {
        NBlockSource::NWork work;
        if(index == blockCount)
        {
            return work;
        }
        const quint32 listed = pack->sizes[static_cast<size_t>(item.firstBlock + index)];
        const quint64 size = std::min(pack->blockSize, item.size - index * pack->blockSize);
        const quint64 stored = listed == 0 ? pack->blockSize : listed;
        if(stored > pack->blockSize)
        {
            ThrowDamaged();
        }
        work = [pack, offset, stored, size]
        {
            return [block = Unpack(pack->file->ReadBlock(offset, stored), static_cast<size_t>(size), pack->isLzma)]() mutable
            {
                return std::move(block);
            };
        };
        offset += stored;
        index++;
        return work;
    };
    NSourcePtr source = std::make_unique<NBlockSource>(pack->blockSize, next);
    return source;
}

// What comes first in the list is not known in advance, but the files follow right behind the list.
[[nodiscard]] QByteArray DecryptList(const NFileReader& file, const QByteArray& list, quint64 listEnd)
{
    constexpr qsizetype KEY_SIZE = 32;
    constexpr quint64 FIRST_OFFSET = 25;
    const QList<QByteArray> keys = file.GetKeys(KEY_NAME, KEY_SIZE);
    for(const QByteArray& key : keys)
    {
        // The start of the chain only matters for the first block. That is a hash that is not used.
        NFeedbackSource source(std::make_unique<NMemorySource>(list), key, {});
        QByteArray plain(list.size(), Qt::Uninitialized);
        source.ReadExact(reinterpret_cast<quint8*>(plain.data()), static_cast<size_t>(plain.size()));
        NByteParser parser(plain);
        parser.Seek(FIRST_OFFSET);
        if(ReadLong(parser) == listEnd)
        {
            return plain;
        }
    }
    ThrowWrongKey(KEY_NAME);
}

}

QStringList NPsarcFormat::GetSuffixes() const
{
    return { QStringLiteral("psarc") };
}

bool NPsarcFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, 12);
    const bool isMatch = head.startsWith("PSAR") && (head.endsWith("zlib") || head.endsWith("lzma"));
    return isMatch;
}

NArchiveReaderPtr NPsarcFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 MAX_NAMES_SIZE = 1024 * 1024 * 1024;
    constexpr quint32 MAX_BLOCK_SIZE = 64 * 1024 * 1024;
    constexpr quint64 HASH_SIZE = 16;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(8); // the magic number and the version
    auto pack = std::make_shared<NPack>();
    pack->file = file;
    pack->isLzma = header.ReadBytes(4) == "lzma";
    const quint32 listEnd = header.ReadBe32();
    const quint32 itemSize = header.ReadBe32();
    const quint32 count = header.ReadBe32();
    const quint32 blockSize = header.ReadBe32();
    const quint32 flags = header.ReadBe32();
    if(itemSize < MIN_ITEM_SIZE || listEnd < HEADER_SIZE || count == 0 || blockSize < 2 || blockSize > MAX_BLOCK_SIZE)
    {
        ThrowDamaged();
    }
    pack->blockSize = blockSize;
    NGamePack::CheckCount(count, itemSize, listEnd - HEADER_SIZE);
    QByteArray listData = file->ReadBlock(HEADER_SIZE, listEnd - HEADER_SIZE);
    if((flags & IS_ENCRYPTED) != 0)
    {
        listData = DecryptList(*file, listData, listEnd);
    }
    NByteParser list(listData);
    std::vector<NItem> items;
    for(quint32 index = 0; index < count; index++)
    {
        const quint64 start = list.GetPos();
        list.Skip(HASH_SIZE);
        NItem item;
        item.firstBlock = list.ReadBe32();
        item.size = ReadLong(list);
        item.offset = ReadLong(list);
        items.push_back(item);
        list.Seek(start + itemSize);
    }
    // Each size takes as many bytes as the size of a block needs.
    const int width = (std::bit_width(blockSize - 1) + 7) / 8;
    while(list.GetLeft() >= static_cast<quint64>(width))
    {
        quint32 size = 0;
        for(int byte = 0; byte < width; byte++)
        {
            size = size << 8 | list.ReadU8();
        }
        pack->sizes.push_back(size);
    }

    // The first file has the names of the others.
    if(items.front().size > MAX_NAMES_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QList<QByteArray> names = NGamePack::ReadAll(*OpenItem(pack, items.front()), MAX_NAMES_SIZE).split('\n');
    auto reader = std::make_unique<NPackedReader>();
    for(size_t index = 1; index < items.size(); index++)
    {
        const NItem& item = items[index];
        const QByteArray name = names.value(static_cast<qsizetype>(index) - 1).trimmed();
        NArchiveEntry entry;
        entry.path = name.isEmpty() ? QStringLiteral("unnamed-%1").arg(index) : NGamePack::CleanPath(name);
        entry.size = static_cast<qint64>(item.size);
        if(item.size == 0)
        {
            reader->AddEntry(std::move(entry));
            continue;
        }
        reader->AddFile(std::move(entry), item.size, std::nullopt, [pack = NPackPtr(pack), item]
                        {
                            NSourcePtr source = OpenItem(pack, item);
                            return source;
                        });
    }
    return reader;
}

}
