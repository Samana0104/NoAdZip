#include "NMpqFormat.h"

#include <QHash>
#include <QtEndian>

#include "NBlockSource.h"
#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"
#include "NProgramFile.h"
#include "NStormBlock.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "MPQ\x1A" };
constexpr QByteArrayView USER_MAGIC{ "MPQ\x1B" };
constexpr QByteArrayView WARCRAFT_MAP_MAGIC{ "HM3W" };
constexpr quint64 HEADER_ALIGNMENT = 512;

constexpr quint32 IS_IMPLODED = 0x100;
constexpr quint32 IS_PACKED = 0x200;
constexpr quint32 IS_ENCRYPTED = 0x10000;
constexpr quint32 HAS_MOVED_KEY = 0x20000;
constexpr quint32 IS_PATCH = 0x100000;
constexpr quint32 IS_SINGLE = 0x1000000;
constexpr quint32 IS_DELETED = 0x2000000;
constexpr quint32 HAS_CHECKSUMS = 0x4000000;
constexpr quint32 EXISTS = 0x80000000;

// The encryption of MPQ, which needs no password: the keys are made from the names of the files.
class NStormCipher final
{
public:
    enum class NHashKind : quint32
    {
        NAME_A = 1,
        NAME_B = 2,
        KEY = 3
    };

    [[nodiscard]] static quint32 Hash(const QByteArray& name, NHashKind kind)
    {
        const NTable& table = GetTable();
        quint32 first = 0x7FED7FED;
        quint32 second = 0xEEEEEEEE;
        for(const char letter : name)
        {
            quint8 value = static_cast<quint8>(letter == '/' ? '\\' : letter);
            value = value >= 'a' && value <= 'z' ? static_cast<quint8>(value - 'a' + 'A') : value;
            first = table[static_cast<quint32>(kind) * 256 + value] ^ (first + second);
            second = value + first + second + (second << 5) + 3;
        }
        return first;
    }

    // Bytes after the last whole number are not encrypted.
    static void Decrypt(quint8* data, size_t size, quint32 key)
    {
        const NTable& table = GetTable();
        quint32 seed = 0xEEEEEEEE;
        for(size_t position = 0; position + sizeof(quint32) <= size; position += sizeof(quint32))
        {
            seed += table[KEY_PART + (key & 0xFF)];
            const quint32 value = qFromLittleEndian<quint32>(data + position) ^ (key + seed);
            key = ((~key << 21) + 0x11111111) | (key >> 11);
            seed = value + seed + (seed << 5) + 3;
            qToLittleEndian(value, data + position);
        }
    }

    // Finds the key of data whose first number is known. isValid checks the second one.
    [[nodiscard]] static std::optional<quint32> FindKey(quint32 firstEncrypted, quint32 secondEncrypted, quint32 first, const std::function<bool(quint32)>& isValid)
    {
        const NTable& table = GetTable();
        const quint32 sum = (firstEncrypted ^ first) - 0xEEEEEEEE; // the key plus a number from the table
        for(quint32 low = 0; low < 256; low++)
        {
            const quint32 key = sum - table[KEY_PART + low];
            if((key & 0xFF) != low)
            {
                continue;
            }
            quint32 seed = 0xEEEEEEEE + table[KEY_PART + low];
            seed = first + seed + (seed << 5) + 3;
            const quint32 nextKey = ((~key << 21) + 0x11111111) | (key >> 11);
            seed += table[KEY_PART + (nextKey & 0xFF)];
            if(isValid(secondEncrypted ^ (nextKey + seed)))
            {
                return key;
            }
        }
        return std::nullopt;
    }

private:
    static constexpr size_t TABLE_SIZE = 0x500;
    static constexpr size_t KEY_PART = 0x400;
    using NTable = std::array<quint32, TABLE_SIZE>;

    [[nodiscard]] static const NTable& GetTable()
    {
        static const NTable table = []
        {
            NTable result{};
            quint32 seed = 0x100001;
            const auto next = [&seed]
            {
                seed = (seed * 125 + 3) % 0x2AAAAB;
                return seed & 0xFFFF;
            };
            for(size_t column = 0; column < 256; column++)
            {
                for(size_t index = column; index < TABLE_SIZE; index += 256)
                {
                    const quint32 high = next() << 16;
                    result[index] = high | next();
                }
            }
            return result;
        }();
        return table;
    }
};

struct NBlockItem
{
    quint64 offset = 0;   // in the file
    quint32 position = 0; // in the pack, for the key
    quint32 packedSize = 0;
    quint32 size = 0;
    quint32 flags = 0;
};

[[nodiscard]] QByteArray ToBytes(const std::vector<quint8>& data)
{
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

[[nodiscard]] std::vector<quint8> ReadUpTo(NByteSource& source, size_t maxSize)
{
    std::vector<quint8> out(maxSize);
    out.resize(source.ReadFully(out.data(), maxSize));
    return out;
}

// Undoes the methods in the first byte, one after another.
[[nodiscard]] std::vector<quint8> UnpackSector(std::span<const quint8> packed, size_t maxSize)
{
    constexpr quint8 HUFFMAN = 0x01;
    constexpr quint8 ZLIB = 0x02;
    constexpr quint8 IMPLODE = 0x08;
    constexpr quint8 BZIP2 = 0x10;
    constexpr quint8 LZMA = 0x12; // not a sum of the others
    constexpr quint8 SPARSE = 0x20;
    constexpr quint8 MONO_SOUND = 0x40;
    constexpr quint8 STEREO_SOUND = 0x80;
    if(packed.empty())
    {
        ThrowDamaged();
    }
    const quint8 methods = packed.front();
    std::vector<quint8> data(packed.begin() + 1, packed.end());
    if(methods == LZMA)
    {
        constexpr quint64 SIZE_FIELD = 8;
        const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(ToBytes(data)));
        const quint8 filter = input->ReadU8();
        const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
        const quint32 dictionarySize = input->ReadLe32();
        input->Skip(SIZE_FIELD);
        if(filter != 0)
        {
            ThrowUnsupported(QStringLiteral("MPQ LZMA filter"));
        }
        NLzmaDecoder decoder(input, props, dictionarySize, maxSize);
        std::vector<quint8> out = ReadUpTo(decoder, maxSize);
        return out;
    }
    if(methods & BZIP2)
    {
        NBzip2Decoder decoder(MakeInput(std::make_unique<NMemorySource>(ToBytes(data))));
        data = ReadUpTo(decoder, maxSize);
    }
    if(methods & IMPLODE)
    {
        data = NStormBlock::Explode(data, maxSize);
    }
    if(methods & ZLIB)
    {
        const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(ToBytes(data)));
        data = ReadUpTo(*source, maxSize);
    }
    if(methods & HUFFMAN)
    {
        data = NStormBlock::UnpackHuffman(data, maxSize);
    }
    if(methods & (STEREO_SOUND | MONO_SOUND))
    {
        data = NStormBlock::UnpackSound(data, (methods & STEREO_SOUND) ? 2 : 1, maxSize);
    }
    if(methods & SPARSE)
    {
        data = NStormBlock::UnpackSparse(data, maxSize);
    }
    return data;
}

[[nodiscard]] std::optional<quint64> FindHeader(const NFileReader& file)
{
    constexpr quint64 MAP_HEADER_SIZE = 512;
    const QByteArray head = file.Peek(0, 16);
    std::optional<quint64> start;
    if(head.startsWith(MAGIC))
    {
        start = 0;
    }
    else if(head.size() == 16 && head.startsWith(USER_MAGIC))
    {
        start = qFromLittleEndian<quint32>(head.constData() + 8);
    }
    else if(head.startsWith(WARCRAFT_MAP_MAGIC))
    {
        start = MAP_HEADER_SIZE;
    }
    else
    {
        start = NProgramFile::FindArchive(file, MAGIC.toByteArray(), [](quint64 position)
                                          {
                                              return position % HEADER_ALIGNMENT == 0;
                                          });
    }
    if(start && file.Peek(*start, 4) != MAGIC)
    {
        start.reset();
    }
    return start;
}

class NMpqParser final
{
public:
    NMpqParser(NFileReaderPtr file, quint64 start)
        : file(std::move(file))
        , start(start)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        ReadTables();
        FindNames();
        for(size_t index = 0; index < this->blocks.size(); index++)
        {
            const NBlockItem& block = this->blocks[index];
            if((block.flags & EXISTS) && !(block.flags & IS_DELETED) && this->isUsed[index])
            {
                AddBlock(index);
            }
        }
        return std::move(this->reader);
    }

private:
    struct NHashItem
    {
        quint32 nameA = 0;
        quint32 nameB = 0;
        quint16 language = 0;
        quint32 block = 0;
    };

    void ReadTables()
    {
        constexpr quint64 HEADER_SIZE = 32;
        constexpr quint64 HASH_ITEM_SIZE = 16;
        constexpr quint64 BLOCK_ITEM_SIZE = 16;
        constexpr quint16 MAX_SECTOR_SHIFT = 16;
        constexpr quint32 FREE = 0xFFFFFFFE; // or never used
        NByteParser header(this->file->ReadBlock(this->start, HEADER_SIZE));
        header.Skip(12);
        const quint16 version = header.ReadLe16();
        const quint16 shift = header.ReadLe16();
        quint64 hashStart = header.ReadLe32();
        quint64 blockStart = header.ReadLe32();
        const quint64 hashCount = header.ReadLe32();
        quint64 blockCount = header.ReadLe32();
        quint64 highStart = 0;
        quint64 hashSize = hashCount * HASH_ITEM_SIZE;
        quint64 blockSize = blockCount * BLOCK_ITEM_SIZE;
        if(shift > MAX_SECTOR_SHIFT)
        {
            ThrowDamaged();
        }
        this->sectorSize = quint32{ 512 } << shift;
        if(version >= 1)
        {
            constexpr quint64 HIGH_FIELDS_SIZE = 12;
            NByteParser high(this->file->ReadBlock(this->start + HEADER_SIZE, HIGH_FIELDS_SIZE));
            highStart = high.ReadLe64();
            hashStart |= static_cast<quint64>(high.ReadLe16()) << 32;
            blockStart |= static_cast<quint64>(high.ReadLe16()) << 32;
        }
        if(version >= 3)
        {
            constexpr quint64 SIZES_START = 0x44;
            NByteParser sizes(this->file->ReadBlock(this->start + SIZES_START, 2 * sizeof(quint64)));
            hashSize = sizes.ReadLe64();
            blockSize = sizes.ReadLe64();
        }
        if(hashCount == 0)
        {
            ThrowUnsupported(QStringLiteral("MPQ without hash table"));
        }
        // Some maps say that they have more blocks than there is room for.
        const quint64 available = this->file->GetSize() - std::min(this->file->GetSize(), this->start + blockStart);
        if(blockSize == blockCount * BLOCK_ITEM_SIZE && blockSize > available)
        {
            blockCount = available / BLOCK_ITEM_SIZE;
            blockSize = blockCount * BLOCK_ITEM_SIZE;
        }
        NByteParser hashes(ReadTable(hashStart, hashSize, hashCount * HASH_ITEM_SIZE, "(hash table)"));
        NByteParser items(ReadTable(blockStart, blockSize, blockCount * BLOCK_ITEM_SIZE, "(block table)"));
        NByteParser highOffsets(highStart > 0 ? this->file->ReadBlock(this->start + highStart, blockCount * sizeof(quint16)) : QByteArray());
        for(quint64 index = 0; index < blockCount; index++)
        {
            NBlockItem block;
            block.position = items.ReadLe32();
            block.packedSize = items.ReadLe32();
            block.size = items.ReadLe32();
            block.flags = items.ReadLe32();
            const quint64 high = highOffsets.GetLeft() > 0 ? highOffsets.ReadLe16() : 0;
            block.offset = this->start + (high << 32 | block.position);
            this->blocks.push_back(block);
        }
        this->isUsed.resize(this->blocks.size());
        this->names.resize(this->blocks.size());
        this->languages.resize(this->blocks.size());
        for(quint64 index = 0; index < hashCount; index++)
        {
            NHashItem item;
            item.nameA = hashes.ReadLe32();
            item.nameB = hashes.ReadLe32();
            item.language = hashes.ReadLe16();
            hashes.Skip(2);
            item.block = hashes.ReadLe32();
            if(item.block < FREE && item.block < this->blocks.size())
            {
                this->isUsed[item.block] = true;
                this->languages[item.block] = item.language;
                this->hashItems.insert(static_cast<quint64>(item.nameA) << 32 | item.nameB, item);
            }
        }
    }

    [[nodiscard]] QByteArray ReadTable(quint64 offset, quint64 storedSize, quint64 size, const QByteArray& keyName) const
    {
        constexpr quint64 MAX_TABLE_SIZE = 256ULL * 1024 * 1024;
        if(size > MAX_TABLE_SIZE || storedSize > size)
        {
            ThrowDamaged();
        }
        QByteArray table = this->file->ReadBlock(this->start + offset, storedSize);
        NStormCipher::Decrypt(reinterpret_cast<quint8*>(table.data()), static_cast<size_t>(table.size()), NStormCipher::Hash(keyName, NStormCipher::NHashKind::KEY));
        if(storedSize < size)
        {
            table = ToBytes(UnpackSector({ reinterpret_cast<const quint8*>(table.constData()), static_cast<size_t>(table.size()) }, static_cast<size_t>(size)));
        }
        return table;
    }

    void SetName(const QByteArray& name)
    {
        const quint64 key = static_cast<quint64>(NStormCipher::Hash(name, NStormCipher::NHashKind::NAME_A)) << 32 | NStormCipher::Hash(name, NStormCipher::NHashKind::NAME_B);
        for(auto found = this->hashItems.constFind(key); found != this->hashItems.constEnd() && found.key() == key; ++found)
        {
            this->names[found->block] = name;
        }
    }

    // The pack only has hashes of the names. A list inside of it has the names, if the game left it there.
    void FindNames()
    {
        constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
        static constexpr std::array KNOWN_NAMES{
            "(listfile)", "(attributes)", "(signature)", "(user data)", "staredit\\scenario.chk", "war3map.j", "scripts\\war3map.j", "war3map.lua", "war3map.w3e",
            "war3map.w3i", "war3map.wtg", "war3map.wct", "war3map.wts", "war3map.w3u", "war3map.w3t", "war3map.w3a", "war3map.w3b", "war3map.w3d", "war3map.w3h",
            "war3map.w3q", "war3map.w3r", "war3map.w3c", "war3map.w3s", "war3map.shd", "war3map.wpm", "war3map.doo", "war3mapUnits.doo", "war3map.mmp", "war3map.imp",
            "war3mapMap.blp", "war3mapMap.tga", "war3mapPreview.tga", "war3mapMisc.txt", "war3mapSkin.txt", "war3mapExtra.txt"
        };
        for(const char* const name : KNOWN_NAMES)
        {
            SetName(name);
        }
        const auto list = std::ranges::find(this->names, QByteArray("(listfile)"));
        if(list == this->names.end())
        {
            return;
        }
        QByteArray text;
        try
        {
            const NSourcePtr source = OpenBlock(this->file, this->blocks[static_cast<size_t>(list - this->names.begin())], *list, this->sectorSize);
            text = NGamePack::ReadAll(*source, MAX_LIST_SIZE);
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() == NArchiveErrorKind::CANCELED || error.GetKind() == NArchiveErrorKind::READ_FAILED)
            {
                throw;
            }
            return; // protected maps have a broken list
        }
        for(const QByteArray& line : text.replace(';', '\n').split('\n'))
        {
            const QByteArray name = line.trimmed();
            if(!name.isEmpty())
            {
                SetName(name);
            }
        }
    }

    void AddBlock(size_t index)
    {
        const NBlockItem& block = this->blocks[index];
        const QByteArray name = this->names[index];
        if(block.offset > this->file->GetSize() || ((block.flags & (IS_PACKED | IS_IMPLODED)) == 0 && block.size > this->file->GetSize() - block.offset))
        {
            this->reader->SetListError(NArchiveError(NArchiveErrorKind::DAMAGED));
            return;
        }
        QString path = NGamePack::CleanPath(name);
        if(name.isEmpty())
        {
            const bool isPlain = (block.flags & (IS_PACKED | IS_IMPLODED | IS_ENCRYPTED)) == 0;
            const QString suffix = isPlain ? NProgramFile::GuessSuffix(*this->file, { block.offset, block.size }) : QStringLiteral("bin");
            path = QStringLiteral("unnamed/%1.%2").arg(index, 6, 10, QLatin1Char('0')).arg(suffix);
        }
        else if(this->languages[index] != 0)
        {
            // The same name can exist once for each language.
            path = QStringLiteral("language-%1/").arg(this->languages[index], 4, 16, QLatin1Char('0')) + path;
        }
        NArchiveEntry entry;
        entry.path = path;
        entry.size = block.size;
        this->reader->AddFile(std::move(entry), block.size, std::nullopt, [source = this->file, block, name, size = this->sectorSize]
                              {
                                  NSourcePtr result = OpenBlock(source, block, name, size);
                                  return result;
                              });
    }

    [[nodiscard]] static NSourcePtr OpenBlock(const NFileReaderPtr& file, const NBlockItem& block, const QByteArray& name, quint32 sectorSize)
    {
        const bool isPacked = (block.flags & (IS_PACKED | IS_IMPLODED)) != 0;
        const bool isEncrypted = (block.flags & IS_ENCRYPTED) != 0;
        if(block.flags & IS_PATCH)
        {
            ThrowUnsupported(QStringLiteral("MPQ patch"));
        }
        if(!isPacked && !isEncrypted)
        {
            NSourcePtr source = std::make_unique<NFileSource>(file, block.offset, block.size);
            return source;
        }
        std::optional<quint32> key;
        if(isEncrypted && !name.isEmpty())
        {
            key = NStormCipher::Hash(name.split('\\').constLast().split('/').constLast(), NStormCipher::NHashKind::KEY);
            key = (block.flags & HAS_MOVED_KEY) ? (*key + block.position) ^ block.size : *key;
        }

        // Each sector stands on its own. For packed files, their positions come first.
        const quint64 unit = (block.flags & IS_SINGLE) ? std::max(block.size, quint32{ 1 }) : sectorSize;
        const quint64 count = (block.size + unit - 1) / unit;
        std::vector<quint32> places;
        if((block.flags & IS_SINGLE) || !isPacked)
        {
            const quint32 total = isPacked ? block.packedSize : block.size;
            for(quint64 index = 0; index <= count; index++)
            {
                places.push_back(static_cast<quint32>(std::min<quint64>(index * unit, total)));
            }
            places.back() = total;
            if(isEncrypted && !key)
            {
                ThrowUnsupported(QStringLiteral("MPQ key"));
            }
        }
        else
        {
            places = ReadPlaces(*file, block, count, sectorSize, key);
        }
        const auto load = [file, block, unit, places = std::move(places), key](quint64 index)
        {
            const size_t size = static_cast<size_t>(std::min<quint64>(unit, block.size - index * unit));
            const quint32 first = places[static_cast<size_t>(index)];
            const quint32 last = places[static_cast<size_t>(index) + 1];
            if(last < first || last - first > unit + HEADER_ALIGNMENT)
            {
                ThrowDamaged();
            }
            const QByteArray bytes = file->ReadBlock(block.offset + first, last - first);
            std::vector<quint8> data(bytes.begin(), bytes.end());
            if(key)
            {
                NStormCipher::Decrypt(data.data(), data.size(), *key + static_cast<quint32>(index));
            }
            if(data.size() < size)
            {
                data = (block.flags & IS_IMPLODED) ? NStormBlock::Explode(data, size) : UnpackSector(data, size);
            }
            if(data.size() < size)
            {
                ThrowDamaged();
            }
            data.resize(size);
            return data;
        };
        NSourcePtr source = std::make_unique<NBlockSource>(count, unit, load);
        return source;
    }

    [[nodiscard]] static std::vector<quint32> ReadPlaces(const NFileReader& file, const NBlockItem& block, quint64 count, quint32 sectorSize, std::optional<quint32>& key)
    {
        const quint64 total = count + 1 + ((block.flags & HAS_CHECKSUMS) ? 1 : 0);
        QByteArray table = file.ReadBlock(block.offset, total * sizeof(quint32));
        if((block.flags & IS_ENCRYPTED) && !key && count > 0)
        {
            // The first position is the size of the table, which is enough to find the key without the name.
            const quint32 tableSize = static_cast<quint32>(table.size());
            NByteParser encrypted(table);
            const quint32 first = encrypted.ReadLe32();
            const quint32 second = encrypted.ReadLe32();
            const auto tableKey = NStormCipher::FindKey(first, second, tableSize, [tableSize, sectorSize](quint32 end)
                                                        {
                                                            return end > tableSize && end - tableSize <= sectorSize;
                                                        });
            if(!tableKey)
            {
                ThrowUnsupported(QStringLiteral("MPQ key"));
            }
            key = *tableKey + 1;
        }
        if(key)
        {
            NStormCipher::Decrypt(reinterpret_cast<quint8*>(table.data()), static_cast<size_t>(table.size()), *key - 1);
        }
        NByteParser parser(table);
        std::vector<quint32> places;
        for(quint64 index = 0; index <= count; index++)
        {
            places.push_back(parser.ReadLe32());
        }
        return places;
    }

    NFileReaderPtr file;
    quint64 start;
    quint32 sectorSize = 0;
    std::vector<NBlockItem> blocks;
    std::vector<bool> isUsed;
    std::vector<QByteArray> names;
    std::vector<quint16> languages;
    QMultiHash<quint64, NHashItem> hashItems; // by both hashes of the name
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NMpqFormat::GetSuffixes() const
{
    return { QStringLiteral("mpq"), QStringLiteral("w3x"), QStringLiteral("w3m"), QStringLiteral("scm"), QStringLiteral("scx"), QStringLiteral("sc2map") };
}

bool NMpqFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindHeader(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NMpqFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<quint64> start = FindHeader(*file);
    if(!start)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NMpqParser(file, *start).Parse();
    return reader;
}

}
