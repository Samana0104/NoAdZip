#include "NUnrealFormat.h"

#include <QtEndian>

#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NUnrealBlock.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x5A6F12E1;
constexpr quint64 HASH_SIZE = 20;
constexpr quint32 NEWEST_VERSION = 12; // has file names in UTF-8 without a zero at the end

// The end of the pack, whose size depends on the version
struct NTrailer
{
    quint32 version = 0;
    quint64 listOffset = 0;
    quint64 listSize = 0;
    bool isListEncrypted = false;
    bool hasShortMethods = false; // version 8 had two forms
    std::vector<NUnrealMethod> methods;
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
        quint64 gapSize = 0; // behind the version
    };
    static constexpr std::array LAYOUTS{
        NLayout{ 1, 3, 0, false, 0 }, NLayout{ 4, 6, 1, false, 0 }, NLayout{ 7, 7, 17, false, 0 },
        NLayout{ 8, 8, 17, false, 4 }, NLayout{ 8, 8, 17, false, 5 }, NLayout{ 9, 9, 17, true, 5 }, NLayout{ 10, NEWEST_VERSION, 17, false, 5 },
        NLayout{ 11, 11, 17, false, 5, 2 } // Black Myth: Wukong
    };
    for(const NLayout& layout : LAYOUTS)
    {
        const quint64 size = layout.startSize + FIXED_SIZE + layout.gapSize + (layout.hasFrozenFlag ? 1 : 0) + layout.methodCount * METHOD_NAME_SIZE;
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
        bytes.Skip(sizeof(quint32) * 2 + layout.gapSize);
        trailer.version = version;
        trailer.listOffset = bytes.ReadLe64();
        trailer.listSize = bytes.ReadLe64();
        bytes.Skip(HASH_SIZE);
        if(layout.hasFrozenFlag && bytes.ReadU8() != 0)
        {
            ThrowUnsupported(QStringLiteral("PAK frozen index"));
        }
        trailer.hasShortMethods = layout.methodCount == 4;
        trailer.methods.push_back(NUnrealMethod::STORED);
        for(quint64 index = 0; index < layout.methodCount; index++)
        {
            trailer.methods.push_back(NUnrealBlock::GetMethod(NGamePack::ReadName(bytes, METHOD_NAME_SIZE)));
        }
        if(layout.methodCount == 0)
        {
            trailer.methods.insert(trailer.methods.end(), { NUnrealMethod::ZLIB, NUnrealMethod::GZIP, NUnrealMethod::UNKNOWN, NUnrealMethod::OODLE });
        }
        return trailer;
    }
    return std::nullopt;
}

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
        const NExtent place{ this->trailer.listOffset, this->trailer.listSize };
        if(this->trailer.isListEncrypted)
        {
            this->key = NUnrealBlock::FindKey(*this->file, place);
        }
        NByteParser list(ReadList(place));
        this->mountPoint = NUnrealBlock::GetFolder(NUnrealBlock::ReadText(list));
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
                const QString name = NUnrealBlock::ReadText(list);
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
            NUnrealBlock::Decrypt(NAes(this->key), reinterpret_cast<quint8*>(list.data()), static_cast<size_t>(list.size()));
        }
        return list;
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
            const QString path = NUnrealBlock::ReadText(folders);
            const quint32 fileCount = folders.ReadLe32();
            for(quint32 index = 0; index < fileCount; index++)
            {
                const QString name = NUnrealBlock::ReadText(folders);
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
            position += item.isEncrypted ? NUnrealBlock::Align(block.size) : block.size;
        }
        return item;
    }

    void AddItem(const QString& name, NItem item)
    {
        const NUnrealMethod method = item.method < this->trailer.methods.size() ? this->trailer.methods[item.method] : NUnrealMethod::UNKNOWN;
        const NExtent whole{ item.offset + GetHeaderSize(item), item.isEncrypted ? NUnrealBlock::Align(item.packedSize) : item.packedSize };
        if(item.blocks.empty() && method != NUnrealMethod::STORED)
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
        this->reader->AddFile(std::move(entry), size, std::nullopt, [source = this->file, item = std::move(item), whole, method, listKey = this->key]
                              {
                                  QByteArray itemKey = listKey;
                                  if(item.isEncrypted && itemKey.isEmpty())
                                  {
                                      itemKey = FindItemKey(source, item, method);
                                  }
                                  NSourcePtr result = OpenItem(source, item, whole, method, itemKey);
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

    // For packs in which only the files are encrypted: the key with which the first block can be unpacked
    [[nodiscard]] static QByteArray FindItemKey(const NFileReaderPtr& file, const NItem& item, NUnrealMethod method)
    {
        const QList<QByteArray> keys = file->GetKeys(NUnrealBlock::KEY_NAME, NUnrealBlock::KEY_SIZE);
        if(method == NUnrealMethod::STORED || item.size == 0)
        {
            return keys.first(); // no way to know
        }
        const quint64 blockSize = item.blocks.size() > 1 ? item.blockSize : item.size;
        for(const QByteArray& key : keys)
        {
            try
            {
                static_cast<void>(NUnrealBlock::Unpack(file, item.blocks.front(), method, key, static_cast<size_t>(std::min({ blockSize, item.size, NUnrealBlock::MAX_SIZE }))));
                return key;
            }
            catch(const NArchiveError& error)
            {
                if(error.GetKind() != NArchiveErrorKind::DAMAGED && error.GetKind() != NArchiveErrorKind::CHECKSUM)
                {
                    throw;
                }
            }
        }
        ThrowWrongKey(NUnrealBlock::KEY_NAME);
    }

    [[nodiscard]] static NSourcePtr OpenItem(const NFileReaderPtr& file, const NItem& item, const NExtent& whole, NUnrealMethod method, const QByteArray& itemKey)
    {
        if(method == NUnrealMethod::UNKNOWN)
        {
            ThrowUnsupported(QStringLiteral("Unreal Engine"));
        }
        const QByteArray key = item.isEncrypted ? itemKey : QByteArray();
        if(method == NUnrealMethod::STORED)
        {
            NSourcePtr source = std::make_unique<NFileSource>(file, whole.offset, whole.size);
            if(item.isEncrypted)
            {
                source = NUnrealBlock::OpenEncrypted(std::move(source), key);
            }
            else if(!item.sha1.isEmpty() && whole.size > 0)
            {
                source = std::make_unique<NChecksumSource>(std::move(source), whole.size, std::make_unique<NHashChecksum>(QCryptographicHash::Sha1, item.sha1));
            }
            return source;
        }
        const quint64 blockSize = item.blocks.size() > 1 ? item.blockSize : item.size;
        if(blockSize > NUnrealBlock::MAX_SIZE || (item.size > 0 && blockSize == 0))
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
            NBlockSource::NBlock block = NUnrealBlock::Unpack(file, item.blocks[static_cast<size_t>(index)], method, key, static_cast<size_t>(std::min(blockSize, item.size - start)));
            return block;
        };
        NSourcePtr source = std::make_unique<NBlockSource>(item.size > 0 ? item.blocks.size() : 0, blockSize, load);
        return source;
    }

    NFileReaderPtr file;
    NTrailer trailer;
    QByteArray key; // empty if the list is not encrypted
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
