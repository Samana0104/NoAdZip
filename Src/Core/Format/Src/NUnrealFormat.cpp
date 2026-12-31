#include "NUnrealFormat.h"

#include <QtEndian>

#include "NAes.h"
#include "NBlockSource.h"
#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NGzipDecoder.h"
#include "NLz4Decoder.h"
#include "NNameDecoder.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x5A6F12E1;
constexpr quint64 HASH_SIZE = 20;
constexpr quint32 NEWEST_VERSION = 11;

enum class NMethod
{
    STORED,
    ZLIB,
    GZIP,
    LZ4,
    ZSTD,
    UNKNOWN // Oodle needs a library that is not free.
};

// The end of the pack, whose size depends on the version
struct NTrailer
{
    quint32 version = 0;
    quint64 listOffset = 0;
    quint64 listSize = 0;
    bool isListEncrypted = false;
    bool hasShortMethods = false; // version 8 had two forms
    std::vector<NMethod> methods;
};

struct NItem
{
    quint64 offset = 0; // of the header in front of the data
    quint64 packedSize = 0;
    quint64 size = 0;
    quint32 method = 0;
    bool isEncrypted = false;
    quint32 blockSize = 0;
    std::vector<NExtent> blocks; // in the pack
    QByteArray sha1;             // of the stored data
};

[[nodiscard]] NMethod GetMethod(const QByteArray& name)
{
    const QByteArray lower = name.toLower();
    NMethod method = NMethod::UNKNOWN;
    if(lower == "zlib")
    {
        method = NMethod::ZLIB;
    }
    else if(lower == "gzip")
    {
        method = NMethod::GZIP;
    }
    else if(lower == "lz4")
    {
        method = NMethod::LZ4;
    }
    else if(lower == "zstd")
    {
        method = NMethod::ZSTD;
    }
    return method;
}

[[nodiscard]] std::optional<NTrailer> ReadTrailer(const NFileReader& file)
{
    constexpr quint64 METHOD_NAME_SIZE = 32;
    constexpr quint64 FIXED_SIZE = 44;
    struct NLayout
    {
        quint32 firstVersion;
        quint32 lastVersion;
        quint64 startSize; // the number of the key and the flag before the magic number
        bool hasFrozenFlag;
        quint64 methodCount;
    };
    static constexpr std::array LAYOUTS{
        NLayout{ 1, 3, 0, false, 0 }, NLayout{ 4, 6, 1, false, 0 }, NLayout{ 7, 7, 17, false, 0 },
        NLayout{ 8, 8, 17, false, 4 }, NLayout{ 8, 8, 17, false, 5 }, NLayout{ 9, 9, 17, true, 5 }, NLayout{ 10, NEWEST_VERSION, 17, false, 5 }
    };
    for(const NLayout& layout : LAYOUTS)
    {
        const quint64 size = layout.startSize + FIXED_SIZE + (layout.hasFrozenFlag ? 1 : 0) + layout.methodCount * METHOD_NAME_SIZE;
        if(file.GetSize() < size)
        {
            continue;
        }
        const QByteArray data = file.Peek(file.GetSize() - size, static_cast<size_t>(size));
        const char* const fixed = data.constData() + layout.startSize;
        const quint32 version = qFromLittleEndian<quint32>(fixed + sizeof(quint32));
        if(qFromLittleEndian<quint32>(fixed) != MAGIC || version < layout.firstVersion || version > layout.lastVersion)
        {
            continue;
        }
        NByteParser bytes(data);
        NTrailer trailer;
        if(layout.startSize > 0)
        {
            bytes.Skip(layout.startSize - 1);
            trailer.isListEncrypted = bytes.ReadU8() != 0;
        }
        bytes.Skip(sizeof(quint32) * 2);
        trailer.version = version;
        trailer.listOffset = bytes.ReadLe64();
        trailer.listSize = bytes.ReadLe64();
        bytes.Skip(HASH_SIZE);
        if(layout.hasFrozenFlag && bytes.ReadU8() != 0)
        {
            ThrowUnsupported(QStringLiteral("PAK frozen index"));
        }
        trailer.hasShortMethods = layout.methodCount == 4;
        trailer.methods.push_back(NMethod::STORED);
        for(quint64 index = 0; index < layout.methodCount; index++)
        {
            trailer.methods.push_back(GetMethod(NGamePack::ReadName(bytes, METHOD_NAME_SIZE)));
        }
        if(layout.methodCount == 0)
        {
            trailer.methods.insert(trailer.methods.end(), { NMethod::ZLIB, NMethod::GZIP, NMethod::UNKNOWN, NMethod::UNKNOWN });
        }
        return trailer;
    }
    return std::nullopt;
}

// The password is the key of the game, as people write it: 64 hexadecimal digits, or Base64.
[[nodiscard]] QByteArray ReadKey(const NFileReader& file)
{
    constexpr qsizetype KEY_SIZE = 32;
    QByteArray text = file.GetPassword().trimmed().toLatin1();
    if(text.startsWith("0x") || text.startsWith("0X"))
    {
        text = text.sliced(2);
    }
    QByteArray key = text.size() == 2 * KEY_SIZE ? QByteArray::fromHex(text) : QByteArray::fromBase64(text);
    if(key.size() != KEY_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    return key;
}

[[nodiscard]] constexpr quint64 AlignToCipher(quint64 size)
{
    return (size + NBlockCipher::BLOCK_SIZE - 1) / NBlockCipher::BLOCK_SIZE * NBlockCipher::BLOCK_SIZE;
}

// Each block is encrypted on its own (ECB). size: whole blocks
void Decrypt(const NAes& aes, quint8* data, size_t size)
{
    for(size_t position = 0; position + NBlockCipher::BLOCK_SIZE <= size; position += NBlockCipher::BLOCK_SIZE)
    {
        std::array<NBlockCipher::NBlock, 1> block;
        NBlockCipher::NBlock previous{};
        std::memcpy(block.data(), data + position, NBlockCipher::BLOCK_SIZE);
        aes.DecryptChain(block, previous);
        std::memcpy(data + position, block.data(), NBlockCipher::BLOCK_SIZE);
    }
}

class NEcbSource final : public NByteSource
{
public:
    NEcbSource(NSourcePtr source, const QByteArray& key)
        : source(std::move(source))
        , aes(key)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->available)
        {
            this->available = this->source->ReadFully(this->buffer.data(), this->buffer.size());
            this->position = 0;
            Decrypt(this->aes, this->buffer.data(), this->available);
        }
        const size_t count = std::min(size, this->available - this->position);
        std::memcpy(out, this->buffer.data() + this->position, count);
        this->position += count;
        return count;
    }

private:
    static constexpr size_t BUFFER_SIZE = 64 * 1024;

    NSourcePtr source;
    NAes aes;
    std::vector<quint8> buffer = std::vector<quint8>(BUFFER_SIZE);
    size_t position = 0;
    size_t available = 0;
};

class NUnrealParser final
{
public:
    NUnrealParser(NFileReaderPtr file, NTrailer trailer)
        : file(std::move(file))
        , trailer(std::move(trailer))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint32 FIRST_ENCODED_VERSION = 10;
        NByteParser list(ReadList({ this->trailer.listOffset, this->trailer.listSize }));
        try
        {
            this->mountPoint = GetFolder(ReadText(list));
        }
        catch(const NArchiveError&)
        {
            if(this->trailer.isListEncrypted)
            {
                throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
            }
            throw;
        }
        const quint32 count = list.ReadLe32();
        if(this->trailer.version >= FIRST_ENCODED_VERSION)
        {
            ReadEncodedList(list);
        }
        else
        {
            constexpr quint64 MIN_ITEM_SIZE = 45;
            NGamePack::CheckCount(count, MIN_ITEM_SIZE, this->trailer.listSize);
            for(quint32 index = 0; index < count; index++)
            {
                const QString name = ReadText(list);
                AddItem(name, ReadItem(list));
            }
        }
        return std::move(this->reader);
    }

private:
    [[nodiscard]] QByteArray ReadList(const NExtent& place) const
    {
        QByteArray list = this->file->ReadBlock(place.offset, place.size);
        if(this->trailer.isListEncrypted)
        {
            Decrypt(NAes(ReadKey(*this->file)), reinterpret_cast<quint8*>(list.data()), static_cast<size_t>(list.size()));
        }
        return list;
    }

    // A negative size stands for UTF-16.
    [[nodiscard]] static QString ReadText(NByteParser& bytes)
    {
        constexpr qint64 MAX_SIZE = 65536;
        const qint64 size = static_cast<qint32>(bytes.ReadLe32());
        if(size > MAX_SIZE || size < -MAX_SIZE)
        {
            ThrowDamaged();
        }
        QString text;
        if(size < 0)
        {
            text = NNameDecoder::DecodeUtf16(bytes.ReadBytes(static_cast<quint64>(-size) * 2));
            text = text.section(QChar(QChar::Null), 0, 0);
        }
        else
        {
            text = QString::fromUtf8(NGamePack::ReadName(bytes, static_cast<quint64>(size)));
        }
        return text;
    }

    // The files are mounted at a folder relative to the program, such as "../../../Game/Content/".
    [[nodiscard]] static QString GetFolder(const QString& mountPoint)
    {
        const bool isRoot = mountPoint.isEmpty() || QString(mountPoint).remove(QLatin1Char('.')).remove(QLatin1Char('/')).isEmpty();
        const QString folder = isRoot ? QString() : NGamePack::CleanPath(mountPoint) + QLatin1Char('/');
        return folder;
    }

    // The size of the header that repeats the item in front of its data
    [[nodiscard]] quint64 GetHeaderSize(const NItem& item) const
    {
        constexpr quint64 FIXED_SIZE = 24 + HASH_SIZE;
        quint64 size = FIXED_SIZE + (this->trailer.hasShortMethods ? 1 : sizeof(quint32));
        size += this->trailer.version == 1 ? sizeof(quint64) : 0;
        if(this->trailer.version >= 3)
        {
            size += 1 + sizeof(quint32);
            size += item.method != 0 ? sizeof(quint32) + item.blocks.size() * 2 * sizeof(quint64) : 0;
        }
        return size;
    }

    [[nodiscard]] NItem ReadItem(NByteParser& list) const
    {
        constexpr quint32 FIRST_RELATIVE_VERSION = 5;
        constexpr quint64 BLOCK_ITEM_SIZE = 16;
        NItem item;
        item.offset = list.ReadLe64();
        item.packedSize = list.ReadLe64();
        item.size = list.ReadLe64();
        item.method = this->trailer.hasShortMethods ? list.ReadU8() : list.ReadLe32();
        list.Skip(this->trailer.version == 1 ? sizeof(quint64) : 0);
        item.sha1 = list.ReadBytes(HASH_SIZE);
        if(this->trailer.version >= 3)
        {
            if(item.method != 0)
            {
                const quint32 count = list.ReadLe32();
                NGamePack::CheckCount(count, BLOCK_ITEM_SIZE, list.GetLeft());
                for(quint32 index = 0; index < count; index++)
                {
                    const quint64 base = this->trailer.version >= FIRST_RELATIVE_VERSION ? item.offset : 0;
                    const quint64 start = list.ReadLe64();
                    const quint64 end = list.ReadLe64();
                    if(end < start)
                    {
                        ThrowDamaged();
                    }
                    item.blocks.push_back({ base + start, end - start });
                }
            }
            item.isEncrypted = (list.ReadU8() & 1) != 0;
            item.blockSize = list.ReadLe32();
        }
        return item;
    }

    // Newer packs have the items in a short form, and the names in another list that is sorted by folder.
    void ReadEncodedList(NByteParser& list)
    {
        const quint64 hashListSize = sizeof(quint64) * 2 + HASH_SIZE;
        list.Skip(sizeof(quint64));
        if(list.ReadLe32() != 0)
        {
            list.Skip(hashListSize);
        }
        if(list.ReadLe32() == 0)
        {
            ThrowUnsupported(QStringLiteral("PAK without names"));
        }
        NExtent place;
        place.offset = list.ReadLe64();
        place.size = list.ReadLe64();
        list.Skip(HASH_SIZE);
        const quint32 encodedSize = list.ReadLe32();
        const QByteArray encoded = list.ReadBytes(encodedSize);
        const quint32 plainCount = list.ReadLe32();
        NGamePack::CheckCount(plainCount, sizeof(quint64), list.GetLeft());
        std::vector<NItem> plainItems;
        for(quint32 index = 0; index < plainCount; index++)
        {
            plainItems.push_back(ReadItem(list));
        }

        NByteParser folders(ReadList(place));
        const quint32 folderCount = folders.ReadLe32();
        for(quint32 folder = 0; folder < folderCount; folder++)
        {
            const QString path = ReadText(folders);
            const quint32 fileCount = folders.ReadLe32();
            for(quint32 index = 0; index < fileCount; index++)
            {
                const QString name = ReadText(folders);
                const qint32 position = static_cast<qint32>(folders.ReadLe32());
                if(position == std::numeric_limits<qint32>::min())
                {
                    continue; // deleted
                }
                if(position >= 0)
                {
                    NByteParser bytes(encoded);
                    bytes.Seek(static_cast<quint64>(position));
                    AddItem(path + name, ReadEncodedItem(bytes));
                }
                else
                {
                    const size_t plainIndex = static_cast<size_t>(-static_cast<qint64>(position) - 1);
                    if(plainIndex >= plainItems.size())
                    {
                        ThrowDamaged();
                    }
                    AddItem(path + name, plainItems[plainIndex]);
                }
            }
        }
    }

    [[nodiscard]] NItem ReadEncodedItem(NByteParser& bytes) const
    {
        constexpr quint32 HAS_SHORT_OFFSET = 1U << 31;
        constexpr quint32 HAS_SHORT_SIZE = 1U << 30;
        constexpr quint32 HAS_SHORT_PACKED_SIZE = 1U << 29;
        constexpr unsigned METHOD_SHIFT = 23;
        constexpr quint32 METHOD_MASK = 0x3F;
        constexpr quint32 IS_ENCRYPTED = 1U << 22;
        constexpr unsigned COUNT_SHIFT = 6;
        constexpr quint32 COUNT_MASK = 0xFFFF;
        constexpr quint32 BLOCK_SIZE_MASK = 0x3F;
        constexpr unsigned BLOCK_SIZE_SHIFT = 11;
        const quint32 bits = bytes.ReadLe32();
        NItem item;
        item.method = (bits >> METHOD_SHIFT) & METHOD_MASK;
        item.isEncrypted = (bits & IS_ENCRYPTED) != 0;
        const quint32 count = (bits >> COUNT_SHIFT) & COUNT_MASK;
        item.blockSize = (bits & BLOCK_SIZE_MASK) == BLOCK_SIZE_MASK ? bytes.ReadLe32() : (bits & BLOCK_SIZE_MASK) << BLOCK_SIZE_SHIFT;
        const auto readNumber = [&bytes, bits](quint32 shortFlag)
        {
            const quint64 number = (bits & shortFlag) ? bytes.ReadLe32() : bytes.ReadLe64();
            return number;
        };
        item.offset = readNumber(HAS_SHORT_OFFSET);
        item.size = readNumber(HAS_SHORT_SIZE);
        item.packedSize = item.method != 0 ? readNumber(HAS_SHORT_PACKED_SIZE) : item.size;
        item.blocks.resize(count);
        quint64 position = item.offset + GetHeaderSize(item);
        const bool hasSizes = count > 1 || item.isEncrypted;
        for(NExtent& block : item.blocks)
        {
            block.offset = position;
            block.size = hasSizes ? bytes.ReadLe32() : item.packedSize;
            position += item.isEncrypted ? AlignToCipher(block.size) : block.size;
        }
        return item;
    }

    void AddItem(const QString& name, NItem item)
    {
        const NMethod method = item.method < this->trailer.methods.size() ? this->trailer.methods[item.method] : NMethod::UNKNOWN;
        const NExtent whole{ item.offset + GetHeaderSize(item), item.isEncrypted ? AlignToCipher(item.packedSize) : item.packedSize };
        if(item.blocks.empty() && method != NMethod::STORED)
        {
            item.blocks.push_back(whole);
        }
        CheckExtent(whole);
        for(const NExtent& block : item.blocks)
        {
            CheckExtent(block);
        }
        NArchiveEntry entry;
        entry.path = this->mountPoint + NGamePack::CleanPath(name);
        entry.size = static_cast<qint64>(item.size);
        entry.isEncrypted = item.isEncrypted;
        const quint64 size = item.size;
        this->reader->AddFile(std::move(entry), size, std::nullopt, [source = this->file, item = std::move(item), whole, method]
                              {
                                  NSourcePtr result = OpenItem(source, item, whole, method);
                                  return result;
                              });
    }

    void CheckExtent(const NExtent& data) const
    {
        if(data.offset > this->file->GetSize() || data.size > this->file->GetSize() - data.offset)
        {
            ThrowDamaged();
        }
    }

    [[nodiscard]] static NSourcePtr OpenItem(const NFileReaderPtr& file, const NItem& item, const NExtent& whole, NMethod method)
    {
        constexpr quint32 MAX_BLOCK_SIZE = 64 * 1024 * 1024;
        if(method == NMethod::UNKNOWN)
        {
            ThrowUnsupported(QStringLiteral("Oodle"));
        }
        const QByteArray key = item.isEncrypted ? ReadKey(*file) : QByteArray();
        if(method == NMethod::STORED)
        {
            NSourcePtr source = std::make_unique<NFileSource>(file, whole.offset, whole.size);
            if(item.isEncrypted)
            {
                source = std::make_unique<NEcbSource>(std::move(source), key);
            }
            else if(!item.sha1.isEmpty() && whole.size > 0)
            {
                source = std::make_unique<NChecksumSource>(std::move(source), whole.size, std::make_unique<NHashChecksum>(QCryptographicHash::Sha1, item.sha1));
            }
            return source;
        }
        const quint64 blockSize = item.blocks.size() > 1 ? item.blockSize : item.size;
        if(blockSize > MAX_BLOCK_SIZE || (item.size > 0 && blockSize == 0))
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const auto load = [file, item, method, key, blockSize](quint64 index)
        {
            const quint64 start = index * blockSize;
            if(start >= item.size)
            {
                ThrowDamaged();
            }
            NBlockSource::NBlock block = UnpackBlock(file, item.blocks[static_cast<size_t>(index)], method, key, static_cast<size_t>(std::min(blockSize, item.size - start)));
            return block;
        };
        NSourcePtr source = std::make_unique<NBlockSource>(item.size > 0 ? item.blocks.size() : 0, blockSize, load);
        return source;
    }

    [[nodiscard]] static NBlockSource::NBlock UnpackBlock(const NFileReaderPtr& file, const NExtent& place, NMethod method, const QByteArray& key, size_t size)
    {
        NSourcePtr source = std::make_unique<NFileSource>(file, place.offset, key.isEmpty() ? place.size : AlignToCipher(place.size));
        if(!key.isEmpty())
        {
            source = std::make_unique<NEcbSource>(std::move(source), key);
        }
        if(method == NMethod::LZ4)
        {
            std::vector<quint8> packed(static_cast<size_t>(place.size));
            source->ReadExact(packed.data(), packed.size());
            std::vector<quint8> unpacked = NLz4Decoder::UnpackBlock(packed, size);
            return unpacked;
        }
        switch(method)
        {
        case NMethod::ZLIB:
            source = NGamePack::OpenZlib(std::move(source));
            break;
        case NMethod::GZIP:
            source = std::make_unique<NGzipDecoder>(MakeInput(std::move(source)));
            break;
        default:
            source = std::make_unique<NZstdDecoder>(MakeInput(std::move(source)));
            break;
        }
        std::vector<quint8> block(size);
        source->ReadExact(block.data(), block.size());
        return block;
    }

    NFileReaderPtr file;
    NTrailer trailer;
    QString mountPoint;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NUnrealFormat::GetSuffixes() const
{
    return { QStringLiteral("pak") };
}

bool NUnrealFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = ReadTrailer(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NUnrealFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NTrailer> trailer = ReadTrailer(*file);
    if(!trailer)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NUnrealParser(file, *trailer).Parse();
    return reader;
}

}
