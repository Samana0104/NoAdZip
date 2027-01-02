#include "NUnrealWriter.h"

#include <QCryptographicHash>

#include "NByteBuilder.h"
#include "NChromiumWriter.h"
#include "NChunkPacker.h"
#include "NFilePacker.h"
#include "NPackField.h"
#include "NQuakeWriter.h"
#include "NWatchSink.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView MOUNT_POINT{ "mountPoint" };
constexpr QLatin1StringView QUAKE{ "Quake" };
constexpr QLatin1StringView CHROMIUM{ "Chromium" };
constexpr QLatin1StringView UNREAL{ "Unreal Engine " }; // The versions of the engine follow.
constexpr quint32 BLOCK_SIZE = 64 * 1024;
constexpr quint32 ZLIB_METHOD = 1; // the first one in the list of the pack
constexpr qsizetype HASH_SIZE = 20;

struct NUnrealItem
{
    quint64 offset = 0;
    quint64 packedSize = 0;
    quint64 size = 0;
    QByteArray hash;
    std::vector<quint32> blocks; // their packed sizes, or nothing if the file is stored

    [[nodiscard]] bool IsPacked() const
    {
        return !this->blocks.empty();
    }
};

struct NKind
{
    const char* engines;
    quint32 version; // of the pack
};

// Engines also open the packs of older ones.
constexpr std::array KINDS{ NKind{ "4.26 - 5", 11 }, NKind{ "4.23 - 4.25", 8 }, NKind{ "4.21, 4.22", 7 }, NKind{ "4.20", 5 }, NKind{ "4.16 - 4.19", 4 }, NKind{ "4.3 - 4.15", 3 } };

// A text has its size in front, with the zero at its end. The size is negative for UTF-16.
void AddText(NByteBuilder& bytes, const QString& text)
{
    const bool isAscii = std::ranges::all_of(text, [](QChar letter)
                                             {
                                                 return letter.unicode() < 0x80;
                                             });
    if(isAscii)
    {
        bytes.AddLe(static_cast<quint32>(text.size() + 1));
        bytes.AddBytes(text.toLatin1());
        bytes.AddU8(0);
        return;
    }
    bytes.AddLe(static_cast<quint32>(-(text.size() + 1)));
    for(const QChar letter : text)
    {
        bytes.AddLe(static_cast<quint16>(letter.unicode()));
    }
    bytes.AddLe(quint16{ 0 });
}

[[nodiscard]] QByteArray Hash(const std::vector<quint8>& data)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha1);
    return hash;
}

// FNV-1a over UTF-16 in small letters. This is how the engine finds a file without its name.
[[nodiscard]] quint64 HashPath(const QString& path, quint64 seed)
{
    constexpr quint64 START = 0xCBF29CE484222325;
    constexpr quint64 PRIME = 0x00000100000001B3;
    quint64 hash = START + seed;
    for(const QChar letter : path.toLower())
    {
        for(const quint8 value : { letter.cell(), letter.row() })
        {
            hash = (hash ^ value) * PRIME;
        }
    }
    return hash;
}

class NUnrealBuilder final
{
public:
    NUnrealBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out, quint32 version)
        : job(job)
        , input(input)
        , out(out)
        , version(version)
        , mountPoint(job.values.value(MOUNT_POINT).trimmed())
        , files(job.GetFiles())
    {
        if(!this->mountPoint.endsWith(QLatin1Char('/')))
        {
            this->mountPoint += QLatin1Char('/');
        }
    }

    void Write()
    {
        constexpr quint32 FIRST_ENCODED_VERSION = 10;
        this->items.resize(static_cast<size_t>(this->files.size()));
        for(size_t index = 0; index < this->items.size(); index++)
        {
            AddFile(this->files.at(static_cast<qsizetype>(index)), this->items[index]);
        }
        this->pool.Finish();
        const quint64 listStart = this->out.GetPos();
        const std::vector<quint8> list = this->version >= FIRST_ENCODED_VERSION ? MakeEncodedList(listStart) : MakeList();
        this->out.Write(list);
        this->out.Write(this->lists.GetBytes());
        WriteTrailer(listStart, list);
    }

private:
    [[nodiscard]] quint64 GetHeaderSize(size_t blockCount) const
    {
        constexpr quint64 FIXED_SIZE = 24 + sizeof(quint32) + HASH_SIZE + 1 + sizeof(quint32);
        return FIXED_SIZE + (blockCount > 0 ? sizeof(quint32) + blockCount * 2 * sizeof(quint64) : 0);
    }

    void AddItem(NByteBuilder& bytes, const NUnrealItem& item, bool isInList) const
    {
        constexpr quint32 FIRST_RELATIVE_VERSION = 5;
        bytes.AddLe(isInList ? item.offset : quint64{ 0 });
        bytes.AddLe(item.packedSize);
        bytes.AddLe(item.size);
        bytes.AddLe(quint32{ item.IsPacked() ? ZLIB_METHOD : 0 });
        bytes.AddBytes(item.hash);
        if(item.IsPacked())
        {
            quint64 position = GetHeaderSize(item.blocks.size()) + (this->version >= FIRST_RELATIVE_VERSION ? 0 : item.offset);
            bytes.AddLe(static_cast<quint32>(item.blocks.size()));
            for(const quint32 size : item.blocks)
            {
                bytes.AddLe(position);
                position += size;
                bytes.AddLe(position);
            }
        }
        bytes.AddU8(0); // not encrypted
        bytes.AddLe(quint32{ item.IsPacked() ? BLOCK_SIZE : 0 });
    }

    void AddFile(const NPackItem& file, NUnrealItem& item)
    {
        const bool isPacked = file.size > 0 && NFilePacker::CanShrink(this->input, file);
        const size_t blockCount = isPacked ? static_cast<size_t>((file.size + BLOCK_SIZE - 1) / BLOCK_SIZE) : 0;
        const auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha1);
        const auto look = [hash](std::span<const quint8> data)
        {
            hash->addData(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())));
        };
        item.size = file.size;
        this->pool.AddStep([this, &item, blockCount]
                           {
                               item.offset = this->out.GetPos();
                               this->out.Write(std::vector<quint8>(static_cast<size_t>(GetHeaderSize(blockCount))));
                           });
        if(isPacked)
        {
            const NSourcePtr source = this->input.Open(file);
            const auto pack = [level = this->job.level](std::span<const quint8> block)
            {
                const std::vector<quint8> packed = NZlibEncoder::Pack(block, level);
                return packed;
            };
            const auto use = [this, &item, look](std::span<const quint8> block, std::vector<quint8>& packed)
            {
                // Every block has to be packed, even if it gets larger.
                const std::vector<quint8> stored = packed.empty() ? NZlibEncoder::Pack(block, NPackLevel::FAST) : std::move(packed);
                look(stored);
                item.blocks.push_back(static_cast<quint32>(stored.size()));
                this->out.Write(stored);
            };
            NChunkPacker::Add(*source, BLOCK_SIZE, &this->input.GetMonitor(), pack, use, this->pool);
        }
        else
        {
            this->pool.AddStep([this, &file, look]
                               {
                                   NWatchSink sink(this->out, look);
                                   this->input.Copy(file, sink);
                               });
        }
        this->pool.AddStep([this, &item, hash, blockCount]
                           {
                               item.packedSize = this->out.GetPos() - item.offset - GetHeaderSize(blockCount);
                               item.hash = hash->result();
                               NByteBuilder header;
                               AddItem(header, item, false);
                               this->out.WriteAt(item.offset, header.GetBytes());
                           });
    }

    [[nodiscard]] std::vector<quint8> MakeList() const
    {
        NByteBuilder list;
        AddText(list, this->mountPoint);
        list.AddLe(static_cast<quint32>(this->items.size()));
        for(size_t index = 0; index < this->items.size(); index++)
        {
            AddText(list, this->files[static_cast<qsizetype>(index)].path);
            AddItem(list, this->items[index], true);
        }
        return list.GetBytes();
    }

    // The items in a short form, and two lists to find them: by the hashes of their paths, and by their folders
    [[nodiscard]] std::vector<quint8> MakeEncodedList(quint64 listStart)
    {
        NByteBuilder encoded;
        std::map<QString, quint32> places;
        for(size_t index = 0; index < this->items.size(); index++)
        {
            places.emplace(this->files[static_cast<qsizetype>(index)].path, static_cast<quint32>(encoded.GetBytes().size()));
            AddEncodedItem(encoded, this->items[index]);
        }
        const quint64 seed = HashPath(this->out.GetPath(), 0) & std::numeric_limits<quint32>::max();
        const std::vector<quint8> hashList = MakeHashList(places, seed);
        const std::vector<quint8> folderList = MakeFolderList(places);

        NByteBuilder text;
        AddText(text, this->mountPoint);
        constexpr quint64 PLACE_SIZE = sizeof(quint32) + 2 * sizeof(quint64) + HASH_SIZE;
        const quint64 listSize = text.GetBytes().size() + sizeof(quint32) + sizeof(quint64) + 2 * PLACE_SIZE + sizeof(quint32) + encoded.GetBytes().size() + sizeof(quint32);
        NByteBuilder list;
        list.AddBytes(text.GetBytes());
        list.AddLe(static_cast<quint32>(this->items.size()));
        list.AddLe(seed);
        quint64 position = listStart + listSize;
        for(const std::vector<quint8>& other : { hashList, folderList })
        {
            list.AddLe(quint32{ 1 });
            list.AddLe(position);
            list.AddLe(static_cast<quint64>(other.size()));
            list.AddBytes(Hash(other));
            position += other.size();
            this->lists.AddBytes(other);
        }
        list.AddLe(static_cast<quint32>(encoded.GetBytes().size()));
        list.AddBytes(encoded.GetBytes());
        list.AddLe(quint32{ 0 }); // items that do not fit the short form
        return list.GetBytes();
    }

    static void AddEncodedItem(NByteBuilder& bytes, const NUnrealItem& item)
    {
        constexpr unsigned OFFSET_BIT = 31;
        constexpr unsigned SIZE_BIT = 30;
        constexpr unsigned PACKED_SIZE_BIT = 29;
        constexpr unsigned METHOD_SHIFT = 23;
        constexpr unsigned COUNT_SHIFT = 6;
        constexpr quint32 MAX_COUNT = 0xFFFF;
        constexpr unsigned BLOCK_SIZE_SHIFT = 11;
        const auto isShort = [](quint64 value)
        {
            return value <= std::numeric_limits<quint32>::max();
        };
        const auto addNumber = [&bytes, &isShort](quint64 value)
        {
            if(isShort(value))
            {
                bytes.AddLe(static_cast<quint32>(value));
            }
            else
            {
                bytes.AddLe(value);
            }
        };
        if(item.blocks.size() > MAX_COUNT)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        quint32 bits = item.IsPacked() ? BLOCK_SIZE >> BLOCK_SIZE_SHIFT : 0;
        bits |= static_cast<quint32>(item.blocks.size()) << COUNT_SHIFT;
        bits |= (item.IsPacked() ? ZLIB_METHOD : 0) << METHOD_SHIFT;
        bits |= quint32{ isShort(item.packedSize) } << PACKED_SIZE_BIT;
        bits |= quint32{ isShort(item.size) } << SIZE_BIT;
        bits |= quint32{ isShort(item.offset) } << OFFSET_BIT;
        bytes.AddLe(bits);
        addNumber(item.offset);
        addNumber(item.size);
        if(item.IsPacked())
        {
            addNumber(item.packedSize);
        }
        if(item.blocks.size() > 1)
        {
            for(const quint32 size : item.blocks)
            {
                bytes.AddLe(size);
            }
        }
    }

    [[nodiscard]] static std::vector<quint8> MakeHashList(const std::map<QString, quint32>& places, quint64 seed)
    {
        NByteBuilder list;
        list.AddLe(static_cast<quint32>(places.size()));
        for(const auto& [path, place] : places)
        {
            list.AddLe(HashPath(path, seed));
            list.AddLe(place);
        }
        list.AddLe(quint32{ 0 }); // a second list of folders, which can be empty
        return list.GetBytes();
    }

    [[nodiscard]] static std::vector<quint8> MakeFolderList(const std::map<QString, quint32>& places)
    {
        // All folders have to be there, also those that only hold other folders.
        std::map<QString, std::vector<std::pair<QString, quint32>>> folders;
        folders[QStringLiteral("/")] = {};
        for(const auto& [path, place] : places)
        {
            for(qsizetype end = path.indexOf(QLatin1Char('/')); end >= 0; end = path.indexOf(QLatin1Char('/'), end + 1))
            {
                folders.try_emplace(path.first(end + 1));
            }
            const qsizetype nameStart = path.lastIndexOf(QLatin1Char('/')) + 1;
            folders[nameStart == 0 ? QStringLiteral("/") : path.first(nameStart)].emplace_back(path.sliced(nameStart), place);
        }
        NByteBuilder list;
        list.AddLe(static_cast<quint32>(folders.size()));
        for(const auto& [folder, names] : folders)
        {
            AddText(list, folder);
            list.AddLe(static_cast<quint32>(names.size()));
            for(const auto& [name, place] : names)
            {
                AddText(list, name);
                list.AddLe(place);
            }
        }
        return list.GetBytes();
    }

    void WriteTrailer(quint64 listStart, const std::vector<quint8>& list)
    {
        constexpr quint32 MAGIC = 0x5A6F12E1;
        constexpr quint32 FIRST_FLAG_VERSION = 4;
        constexpr quint32 FIRST_KEY_VERSION = 7;
        constexpr quint32 FIRST_NAME_VERSION = 8;
        constexpr qsizetype KEY_ID_SIZE = 16;
        constexpr qsizetype METHOD_NAME_SIZE = 32;
        constexpr qsizetype METHOD_COUNT = 5;
        NByteBuilder trailer;
        if(this->version >= FIRST_KEY_VERSION)
        {
            trailer.AddBytes(QByteArray(KEY_ID_SIZE, '\0'));
        }
        if(this->version >= FIRST_FLAG_VERSION)
        {
            trailer.AddU8(0); // The list is not encrypted.
        }
        trailer.AddLe(MAGIC);
        trailer.AddLe(this->version);
        trailer.AddLe(listStart);
        trailer.AddLe(static_cast<quint64>(list.size()));
        trailer.AddBytes(Hash(list));
        if(this->version >= FIRST_NAME_VERSION)
        {
            trailer.AddBytes(NPackField::Pad(QByteArrayLiteral("Zlib"), METHOD_COUNT * METHOD_NAME_SIZE));
        }
        this->out.Write(trailer.GetBytes());
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    quint32 version;
    QString mountPoint;
    QList<NPackItem> files;
    std::vector<NUnrealItem> items;
    NByteBuilder lists; // that follow the main one
    NOrderedPool pool{ std::max(1U, std::thread::hardware_concurrency()) };
};

}

QStringList NUnrealWriter::GetSuffixes() const
{
    return { QStringLiteral("pak") };
}

QList<NPackSlot> NUnrealWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QStringList kinds;
    for(const NKind& kind : KINDS)
    {
        kinds.push_back(UNREAL + QLatin1StringView(kind.engines));
    }
    kinds << QUAKE << CHROMIUM;
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { KIND, NSlotKind::CHOICE, {}, true, kinds, kinds.constFirst() },
        { MOUNT_POINT, NSlotKind::ONE_TEXT, {}, false, {}, QStringLiteral("../../../") },
    };
}

bool NUnrealWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NUnrealWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = job.values.value(KIND);
    const auto kind = std::ranges::find_if(KINDS, [&name](const NKind& candidate)
                                           {
                                               return name == UNREAL + QLatin1StringView(candidate.engines);
                                           });
    if(name == CHROMIUM)
    {
        NChromiumWriter::WritePak(job, input, out);
    }
    else if(kind == KINDS.end())
    {
        NQuakeWriter::WritePak(job, input, out);
    }
    else
    {
        NUnrealBuilder(job, input, out, kind->version).Write();
    }
}

}
