#include "NUnityBundle.h"

#include "NBlockImage.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NLz4Decoder.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_LIST_SIZE = 64ULL * 1024 * 1024;
constexpr quint64 MAX_WHOLE_SIZE = 1024ULL * 1024 * 1024; // of data that can only be unpacked at once

enum class NMethod : quint32
{
    STORED = 0,
    LZMA = 1,
    LZ4 = 2,
    LZ4_HIGH = 3 // packed better, but unpacked in the same way
};

struct NBlock
{
    quint64 offset = 0;
    quint32 packedSize = 0;
    quint32 size = 0;
    NMethod method = NMethod::STORED;
};

[[nodiscard]] std::vector<quint8> Unpack(const QByteArray& packed, NMethod method, quint64 size)
{
    std::vector<quint8> data;
    switch(method)
    {
    case NMethod::STORED:
        data.assign(packed.begin(), packed.end());
        break;
    case NMethod::LZMA:
    {
        const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packed));
        const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
        const quint32 dictionarySize = input->ReadLe32();
        data.resize(static_cast<size_t>(size));
        NLzmaDecoder(input, props, dictionarySize, size).ReadExact(data.data(), data.size());
        break;
    }
    case NMethod::LZ4:
    case NMethod::LZ4_HIGH:
        data = NLz4Decoder::UnpackBlock({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) }, static_cast<size_t>(size));
        break;
    default:
        ThrowUnsupported(QStringLiteral("Unity method %1").arg(static_cast<quint32>(method)));
    }
    if(data.size() != size)
    {
        ThrowDamaged();
    }
    return data;
}

// Data that is unpacked when it is needed first, and then stays in memory
[[nodiscard]] NFileReaderPtr OpenWhole(const NFileReaderPtr& file, quint64 size, std::function<std::vector<quint8>()> load)
{
    if(size > MAX_WHOLE_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    struct NWhole
    {
        std::once_flag isLoaded;
        std::vector<quint8> data;
    };
    const auto whole = std::make_shared<NWhole>();
    const auto view = std::make_shared<NFileReader>(file, size, [whole, load = std::move(load)](quint64 offset, quint8* out, size_t wanted)
                                                    {
                                                        std::call_once(whole->isLoaded, [&whole, &load]
                                                                       {
                                                                           whole->data = load();
                                                                       });
                                                        const size_t start = static_cast<size_t>(std::min<quint64>(offset, whole->data.size()));
                                                        const size_t count = std::min(wanted, whole->data.size() - start);
                                                        std::copy_n(whole->data.begin() + static_cast<ptrdiff_t>(start), count, out);
                                                        return count;
                                                    });
    return view;
}

[[nodiscard]] NFileReaderPtr OpenBlocks(const NFileReaderPtr& file, const std::vector<NBlock>& blocks)
{
    constexpr quint64 MAX_BLOCK_SIZE = 16ULL * 1024 * 1024;
    quint64 size = 0;
    bool isEven = true;
    for(size_t index = 0; index < blocks.size(); index++)
    {
        size += blocks[index].size;
        isEven = isEven && (blocks[index].size == blocks.front().size || (index + 1 == blocks.size() && blocks[index].size <= blocks.front().size));
    }
    const auto loadBlock = [file, blocks](quint64 index)
    {
        const NBlock& block = blocks[static_cast<size_t>(index)];
        std::vector<quint8> data = Unpack(file->ReadBlock(block.offset, block.packedSize), block.method, block.size);
        return data;
    };
    NFileReaderPtr view;
    if(isEven && !blocks.empty() && blocks.front().size <= MAX_BLOCK_SIZE)
    {
        view = NBlockImage::Open(file, size, blocks.front().size, loadBlock);
    }
    else
    {
        view = OpenWhole(file, size, [loadBlock, count = blocks.size()]
                         {
                             std::vector<quint8> data;
                             for(size_t index = 0; index < count; index++)
                             {
                                 const std::vector<quint8> block = loadBlock(index);
                                 data.insert(data.end(), block.begin(), block.end());
                             }
                             return data;
                         });
    }
    return view;
}

[[nodiscard]] NUnityBundle::NItem MakeItem(const NFileReaderPtr& data, const QByteArray& name, const NExtent& extent)
{
    if(extent.offset > data->GetSize() || extent.size > data->GetSize() - extent.offset)
    {
        ThrowDamaged();
    }
    return { NGamePack::CleanPath(name), std::make_shared<NFileReader>(data, std::vector<NExtent>{ extent }) };
}

// Reads the fields that all kinds have in common, and returns the start of the rest.
[[nodiscard]] NByteParser ReadStart(const NFileReader& file, quint32& version)
{
    constexpr size_t MAX_HEADER_SIZE = 4096;
    NByteParser header(file.Peek(0, MAX_HEADER_SIZE));
    static_cast<void>(header.ReadCString()); // the kind
    version = header.ReadBe32();
    static_cast<void>(header.ReadCString()); // the version of the player
    static_cast<void>(header.ReadCString()); // the version of the editor
    return header;
}

[[nodiscard]] std::vector<NUnityBundle::NItem> OpenNew(const NFileReaderPtr& file)
{
    constexpr quint32 METHOD_MASK = 0x3F;
    constexpr quint32 IS_LIST_AT_END = 0x80;
    constexpr quint32 HAS_PADDING = 0x200;
    constexpr quint32 ALIGNED_VERSION = 7;
    constexpr quint64 ALIGNMENT = 16;
    constexpr quint64 HASH_SIZE = 16;
    constexpr quint64 BLOCK_ITEM_SIZE = 10;
    const auto align = [](quint64 value)
    {
        return (value + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    };
    quint32 version = 0;
    NByteParser header = ReadStart(*file, version);
    header.Skip(sizeof(quint64));
    const quint32 packedListSize = header.ReadBe32();
    const quint32 listSize = header.ReadBe32();
    const quint32 flags = header.ReadBe32();
    if(listSize > MAX_LIST_SIZE || packedListSize > file->GetSize())
    {
        ThrowDamaged();
    }
    quint64 dataStart = version >= ALIGNED_VERSION ? align(header.GetPos()) : header.GetPos();
    quint64 listStart = dataStart;
    if(flags & IS_LIST_AT_END)
    {
        listStart = file->GetSize() - packedListSize;
    }
    else
    {
        dataStart += packedListSize;
    }
    if(flags & HAS_PADDING)
    {
        dataStart = align(dataStart);
    }
    const std::vector<quint8> list = Unpack(file->ReadBlock(listStart, packedListSize), static_cast<NMethod>(flags & METHOD_MASK), listSize);
    NByteParser parser(QByteArray(reinterpret_cast<const char*>(list.data()), static_cast<qsizetype>(list.size())));
    parser.Skip(HASH_SIZE);
    const quint32 blockCount = parser.ReadBe32();
    NGamePack::CheckCount(blockCount, BLOCK_ITEM_SIZE, listSize);
    std::vector<NBlock> blocks;
    for(quint32 index = 0; index < blockCount; index++)
    {
        NBlock block;
        block.offset = dataStart;
        block.size = parser.ReadBe32();
        block.packedSize = parser.ReadBe32();
        block.method = static_cast<NMethod>(parser.ReadBe16() & METHOD_MASK);
        dataStart += block.packedSize;
        blocks.push_back(block);
    }
    const NFileReaderPtr data = OpenBlocks(file, blocks);
    std::vector<NUnityBundle::NItem> items;
    const quint32 itemCount = parser.ReadBe32();
    for(quint32 index = 0; index < itemCount; index++)
    {
        NExtent extent;
        extent.offset = parser.ReadBe64();
        extent.size = parser.ReadBe64();
        parser.Skip(sizeof(quint32));
        items.push_back(MakeItem(data, parser.ReadCString(), extent));
    }
    return items;
}

// Until Unity 5: all files in one stream, which can be packed
[[nodiscard]] std::vector<NUnityBundle::NItem> OpenOld(const NFileReaderPtr& file, bool isPacked)
{
    constexpr quint32 HASH_VERSION = 4;
    constexpr quint64 HASH_SIZE = 20;
    constexpr quint64 LZMA_HEADER_SIZE = 13;
    constexpr quint64 PROPS_SIZE = 5;
    quint32 version = 0;
    NByteParser header = ReadStart(*file, version);
    if(version >= HASH_VERSION)
    {
        header.Skip(HASH_SIZE);
    }
    header.Skip(sizeof(quint32));
    const quint32 dataStart = header.ReadBe32();
    header.Skip(sizeof(quint32));
    const quint32 levelCount = header.ReadBe32();
    quint32 packedSize = 0;
    for(quint32 index = 0; index < levelCount; index++)
    {
        packedSize = header.ReadBe32(); // counted from the start, so that the last one is the whole size
        header.Skip(sizeof(quint32));
    }
    NFileReaderPtr data = std::make_shared<NFileReader>(file, std::vector<NExtent>{ { dataStart, file->GetSize() - std::min<quint64>(dataStart, file->GetSize()) } });
    if(isPacked)
    {
        const quint64 size = NByteParser(data->ReadBlock(PROPS_SIZE, sizeof(quint64))).ReadLe64();
        data = OpenWhole(file, size, [file, dataStart, packedSize, size]
                         {
                             const QByteArray packed = file->ReadBlock(dataStart, packedSize);
                             if(packedSize < LZMA_HEADER_SIZE)
                             {
                                 ThrowDamaged();
                             }
                             std::vector<quint8> unpacked = Unpack(packed.first(PROPS_SIZE) + packed.sliced(LZMA_HEADER_SIZE), NMethod::LZMA, size);
                             return unpacked;
                         });
    }
    std::vector<NUnityBundle::NItem> items;
    NByteParser parser(data->Peek(0, static_cast<size_t>(std::min<quint64>(MAX_LIST_SIZE, data->GetSize()))));
    const quint32 count = parser.ReadBe32();
    for(quint32 index = 0; index < count; index++)
    {
        const QByteArray name = parser.ReadCString();
        NExtent extent;
        extent.offset = parser.ReadBe32();
        extent.size = parser.ReadBe32();
        items.push_back(MakeItem(data, name, extent));
    }
    return items;
}

}

bool NUnityBundle::IsMatch(const NFileReader& file)
{
    const QByteArray magic = file.Peek(0, 9);
    const bool isMatch = magic.startsWith(QByteArrayLiteral("UnityFS\0")) || magic == QByteArrayLiteral("UnityRaw\0") || magic == QByteArrayLiteral("UnityWeb\0");
    return isMatch;
}

std::vector<NUnityBundle::NItem> NUnityBundle::Open(const NFileReaderPtr& file)
{
    const QByteArray magic = file->Peek(0, 8);
    std::vector<NItem> items = magic.startsWith("UnityFS") ? OpenNew(file) : OpenOld(file, magic == "UnityWeb");
    return items;
}

}
