#include "NUnrealStoreFormat.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QtEndian>

#include "NGamePack.h"
#include "NUnrealBlock.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "-==--==--==--==-" };
constexpr quint64 HEADER_SIZE = 144;
constexpr quint32 NO_INDEX = 0xFFFFFFFF;

struct NHeader
{
    quint8 version = 0;
    quint32 itemCount = 0;
    quint32 blockCount = 0;
    quint32 methodCount = 0;
    quint32 blockSize = 0; // unpacked
    quint32 folderListSize = 0;
    quint32 partCount = 1;
    bool isEncrypted = false;
    bool isSigned = false;
    quint32 hashCount = 0;
    quint64 partSize = 0;
    quint32 otherHashCount = 0;
};

struct NItem
{
    quint64 offset = 0; // in the unpacked data
    quint64 size = 0;
};

// Where things are in the joined file: the list, and all files with data
struct NStore
{
    NFileReaderPtr file;
    NHeader header;
    std::vector<quint64> partStarts;
    QByteArray blocks; // as in the file
    std::vector<NUnrealMethod> methods;
    QByteArray key;
};

class NUnrealStoreParser final
{
    static constexpr quint64 NAME_SIZE = 12;
    static constexpr quint64 PLACE_SIZE = 10;
    static constexpr quint64 BLOCK_ITEM_SIZE = 12;
    static constexpr quint64 METHOD_NAME_SIZE = 32;

public:
    explicit NUnrealStoreParser(NFileReaderPtr file)
    {
        this->store->file = std::move(file);
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 BLOCK_HASH_SIZE = 20;
        ReadHeader();
        const NHeader& header = this->store->header;
        const QByteArray names = Read(header.itemCount * NAME_SIZE);
        const QByteArray places = Read(header.itemCount * PLACE_SIZE);
        static_cast<void>(Read((quint64{ header.hashCount } + header.otherHashCount) * sizeof(quint32)));
        this->store->blocks = Read(header.blockCount * BLOCK_ITEM_SIZE);
        NByteParser methods(Read(header.methodCount * METHOD_NAME_SIZE));
        this->store->methods.push_back(NUnrealMethod::STORED);
        for(quint32 index = 0; index < header.methodCount; index++)
        {
            this->store->methods.push_back(NUnrealBlock::GetMethod(NGamePack::ReadName(methods, METHOD_NAME_SIZE)));
        }
        if(header.isSigned)
        {
            const quint64 signatureSize = qFromLittleEndian<quint32>(Read(sizeof(quint32)).constData());
            this->position += signatureSize * 2 + header.blockCount * BLOCK_HASH_SIZE;
        }
        const NExtent folders{ this->position, header.folderListSize };
        AddParts();

        ReadItems(places);
        this->paths.resize(header.itemCount);
        if(folders.size > 0)
        {
            ReadFolders(folders);
        }
        else if(header.isEncrypted)
        {
            this->store->key = this->store->file->GetKeys(NUnrealBlock::KEY_NAME, NUnrealBlock::KEY_SIZE).first(); // no way to know which one
        }
        for(quint32 index = 0; index < header.itemCount; index++)
        {
            AddItem(index, names.sliced(static_cast<qsizetype>(index * NAME_SIZE), NAME_SIZE));
        }
        return std::move(this->reader);
    }

private:
    [[nodiscard]] QByteArray Read(quint64 size)
    {
        QByteArray bytes = this->store->file->ReadBlock(this->position, size);
        this->position += size;
        return bytes;
    }

    void ReadHeader()
    {
        constexpr quint8 NEWEST_VERSION = 8;
        constexpr quint8 FIRST_WITH_PARTS = 3;
        constexpr quint8 FIRST_WITH_HASHES = 4;
        constexpr quint8 FIRST_WITH_OTHER_HASHES = 5;
        constexpr quint8 IS_ENCRYPTED = 2;
        constexpr quint8 IS_SIGNED = 4;
        constexpr quint64 ID_SIZE = 24;
        NByteParser bytes(Read(HEADER_SIZE));
        NHeader& header = this->store->header;
        bytes.Skip(static_cast<quint64>(MAGIC.size()));
        header.version = bytes.ReadU8();
        bytes.Skip(3);
        if(header.version > NEWEST_VERSION)
        {
            ThrowUnsupported(QStringLiteral("UTOC %1").arg(header.version));
        }
        this->position = bytes.ReadLe32();
        header.itemCount = bytes.ReadLe32();
        header.blockCount = bytes.ReadLe32();
        if(bytes.ReadLe32() != BLOCK_ITEM_SIZE || this->position < HEADER_SIZE)
        {
            ThrowDamaged();
        }
        header.methodCount = bytes.ReadLe32();
        if(bytes.ReadLe32() != METHOD_NAME_SIZE && header.methodCount > 0)
        {
            ThrowDamaged();
        }
        header.blockSize = bytes.ReadLe32();
        header.folderListSize = bytes.ReadLe32();
        const quint32 partCount = bytes.ReadLe32();
        bytes.Skip(ID_SIZE);
        const quint8 flags = bytes.ReadU8();
        header.isEncrypted = (flags & IS_ENCRYPTED) != 0;
        header.isSigned = (flags & IS_SIGNED) != 0;
        bytes.Skip(3);
        const quint32 hashCount = bytes.ReadLe32();
        header.partSize = bytes.ReadLe64();
        const quint32 otherHashCount = bytes.ReadLe32();
        header.hashCount = header.version >= FIRST_WITH_HASHES ? hashCount : 0;
        header.otherHashCount = header.version >= FIRST_WITH_OTHER_HASHES ? otherHashCount : 0;
        if(header.version >= FIRST_WITH_PARTS)
        {
            header.partCount = std::max(partCount, 1U);
        }
        if(header.partCount == 1 || header.partSize == 0)
        {
            header.partCount = 1;
            header.partSize = std::numeric_limits<quint64>::max();
        }
        if(header.blockSize == 0 || header.blockSize > NUnrealBlock::MAX_SIZE)
        {
            ThrowDamaged();
        }
        NGamePack::CheckCount(header.itemCount, NAME_SIZE + PLACE_SIZE, this->store->file->GetSize());
        NGamePack::CheckCount(header.blockCount, BLOCK_ITEM_SIZE, this->store->file->GetSize());
        NGamePack::CheckCount(header.methodCount, METHOD_NAME_SIZE, this->store->file->GetSize());
    }

    // "name.ucas", "name_s1.ucas", and so on
    void AddParts()
    {
        constexpr quint32 MAX_PARTS = 1000;
        if(this->store->file->GetPath().isEmpty())
        {
            this->store->partStarts.push_back(this->position + this->store->header.folderListSize); // only in memory, with the data behind the list
            return;
        }
        const QFileInfo list(this->store->file->GetPath());
        const QString base = list.path() + QLatin1Char('/') + list.completeBaseName();
        if(this->store->header.partCount > MAX_PARTS)
        {
            ThrowDamaged();
        }
        for(quint32 part = 0; part < this->store->header.partCount; part++)
        {
            const QString path = (part == 0 ? base : QStringLiteral("%1_s%2").arg(base).arg(part)) + QStringLiteral(".ucas");
            this->store->partStarts.push_back(this->store->file->GetSize());
            if(QFileInfo(path).isFile())
            {
                this->store->file->AddPart(path);
            }
            else if(this->store->header.blockCount > 0)
            {
                throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, path);
            }
        }
    }

    void ReadItems(const QByteArray& places)
    {
        constexpr unsigned NUMBER_SIZE = 5; // highest byte first
        const auto* bytes = reinterpret_cast<const quint8*>(places.constData());
        const auto readNumber = [&bytes]
        {
            quint64 number = 0;
            for(unsigned index = 0; index < NUMBER_SIZE; index++)
            {
                number = number << 8 | bytes[index];
            }
            bytes += NUMBER_SIZE;
            return number;
        };
        const quint64 totalSize = quint64{ this->store->header.blockCount } * this->store->header.blockSize;
        this->items.resize(this->store->header.itemCount);
        for(NItem& item : this->items)
        {
            item.offset = readNumber();
            item.size = readNumber();
            if(item.size > 0 && (item.offset > totalSize || item.size > totalSize - item.offset))
            {
                ThrowDamaged();
            }
        }
    }

    // Folders and files are linked lists of numbers. All names come at the end.
    void ReadFolders(const NExtent& place)
    {
        struct NFolder
        {
            quint32 name = 0;
            quint32 firstFolder = 0;
            quint32 nextFolder = 0;
            quint32 firstFile = 0;
        };
        struct NFile
        {
            quint32 name = 0;
            quint32 nextFile = 0;
            quint32 item = 0;
        };
        const NFileReader& file = *this->store->file;
        QByteArray list = file.ReadBlock(place.offset, place.size);
        if(this->store->header.isEncrypted)
        {
            this->store->key = NUnrealBlock::FindKey(file, place);
            NUnrealBlock::Decrypt(NAes(this->store->key), reinterpret_cast<quint8*>(list.data()), static_cast<size_t>(list.size()));
        }
        NByteParser bytes(list);
        const QString root = NUnrealBlock::GetFolder(NUnrealBlock::ReadText(bytes));
        std::vector<NFolder> folders(ReadCount(bytes, sizeof(NFolder)));
        for(NFolder& folder : folders)
        {
            folder = { bytes.ReadLe32(), bytes.ReadLe32(), bytes.ReadLe32(), bytes.ReadLe32() };
        }
        std::vector<NFile> files(ReadCount(bytes, sizeof(NFile)));
        for(NFile& item : files)
        {
            item = { bytes.ReadLe32(), bytes.ReadLe32(), bytes.ReadLe32() };
        }
        QStringList names;
        const quint32 nameCount = ReadCount(bytes, sizeof(quint32));
        for(quint32 index = 0; index < nameCount; index++)
        {
            names.append(NUnrealBlock::ReadText(bytes));
        }

        struct NStep
        {
            quint32 folder = 0;
            QString path;
        };
        std::vector<NStep> steps;
        if(!folders.empty())
        {
            steps.push_back({ 0, root });
        }
        // Each folder and file is used once, so a list that runs in circles ends here.
        size_t folderCount = 0;
        size_t fileCount = 0;
        while(!steps.empty())
        {
            const NStep step = std::move(steps.back());
            steps.pop_back();
            for(quint32 index = folders[step.folder].firstFile; index != NO_INDEX; index = files[index].nextFile)
            {
                fileCount++;
                if(index >= files.size() || fileCount > files.size() || files[index].name >= static_cast<quint32>(names.size()) || files[index].item >= this->paths.size())
                {
                    ThrowDamaged();
                }
                this->paths[files[index].item] = step.path + names[files[index].name];
            }
            for(quint32 index = folders[step.folder].firstFolder; index != NO_INDEX; index = folders[index].nextFolder)
            {
                folderCount++;
                if(index >= folders.size() || folderCount > folders.size() || folders[index].name >= static_cast<quint32>(names.size()))
                {
                    ThrowDamaged();
                }
                steps.push_back({ index, step.path + names[folders[index].name] + QLatin1Char('/') });
            }
        }
    }

    [[nodiscard]] static quint32 ReadCount(NByteParser& bytes, quint64 itemSize)
    {
        const quint32 count = bytes.ReadLe32();
        NGamePack::CheckCount(count, itemSize, bytes.GetLeft());
        return count;
    }

    // Data that belongs to no file, such as the list of all packages, gets its number as the name.
    void AddItem(quint32 index, const QByteArray& name)
    {
        const NItem& item = this->items[index];
        const QString& path = this->paths[index];
        NArchiveEntry entry;
        entry.path = path.isEmpty() ? QStringLiteral("Chunks/%1.bin").arg(QString::fromLatin1(name.toHex())) : NGamePack::CleanPath(path);
        entry.size = static_cast<qint64>(item.size);
        entry.isEncrypted = this->store->header.isEncrypted;
        this->reader->AddFile(std::move(entry), item.size, std::nullopt, [shared = std::shared_ptr<const NStore>(this->store), item]
                              {
                                  const quint64 blockSize = shared->header.blockSize;
                                  const quint64 first = item.offset / blockSize;
                                  const quint64 count = item.size > 0 ? (item.offset + item.size - 1) / blockSize - first + 1 : 0;
                                  NSourcePtr source = std::make_unique<NBlockSource>(count, blockSize, [shared, item, first](quint64 index)
                                                                                     {
                                                                                         NBlockSource::NBlock block = UnpackBlock(*shared, item, first + index);
                                                                                         return block;
                                                                                     });
                                  return source;
                              });
    }

    // Returns the part of the block that belongs to the item.
    [[nodiscard]] static NBlockSource::NBlock UnpackBlock(const NStore& store, const NItem& item, quint64 index)
    {
        constexpr unsigned OFFSET_BITS = 40;
        constexpr quint32 SIZE_MASK = 0xFFFFFF;
        constexpr unsigned METHOD_SHIFT = 24;
        const char* const place = store.blocks.constData() + index * BLOCK_ITEM_SIZE;
        const quint64 start = qFromLittleEndian<quint64>(place);
        const quint32 sizeInfo = qFromLittleEndian<quint32>(place + sizeof(quint64));
        const quint64 offset = start & ((quint64{ 1 } << OFFSET_BITS) - 1);
        const quint64 packedSize = start >> OFFSET_BITS;
        const quint32 size = sizeInfo & SIZE_MASK;
        const quint32 method = sizeInfo >> METHOD_SHIFT;
        const quint64 part = offset / store.header.partSize;
        const quint64 blockStart = index * store.header.blockSize;
        const quint64 from = std::max(item.offset, blockStart) - blockStart;
        const quint64 to = std::min(item.offset + item.size - blockStart, quint64{ store.header.blockSize });
        if(part >= store.partStarts.size() || method >= store.methods.size() || to > size)
        {
            ThrowDamaged();
        }
        const NExtent data{ store.partStarts[static_cast<size_t>(part)] + offset % store.header.partSize, packedSize };
        NBlockSource::NBlock block = NUnrealBlock::Unpack(store.file, data, store.methods[method], store.key, size);
        block.resize(static_cast<size_t>(to));
        block.erase(block.begin(), block.begin() + static_cast<qptrdiff>(from));
        return block;
    }

    std::shared_ptr<NStore> store = std::make_shared<NStore>();
    quint64 position = 0; // in the list
    std::vector<NItem> items;
    std::vector<QString> paths;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NUnrealStoreFormat::GetSuffixes() const
{
    return { QStringLiteral("utoc"), QStringLiteral("ucas") };
}

QString NUnrealStoreFormat::GetListPath(const NFileReader& file)
{
    static const QRegularExpression PART_NUMBER(QStringLiteral("_s\\d+$"));
    const QFileInfo info(file.GetPath());
    QString path;
    if(info.suffix().compare(QLatin1StringView("ucas"), Qt::CaseInsensitive) == 0)
    {
        const QString base = info.path() + QLatin1Char('/') + info.completeBaseName();
        path = base + QStringLiteral(".utoc");
        if(!QFileInfo(path).isFile())
        {
            path = QString(base).remove(PART_NUMBER) + QStringLiteral(".utoc");
        }
    }
    return path;
}

bool NUnrealStoreFormat::IsMatch(const NFileReader& file) const
{
    const QString listPath = GetListPath(file);
    const bool isMatch = listPath.isEmpty() ? file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC : file.GetPartCount() == 1;
    return isMatch;
}

NArchiveReaderPtr NUnrealStoreFormat::Open(const NFileReaderPtr& file) const
{
    const QString listPath = GetListPath(*file);
    if(!listPath.isEmpty())
    {
        if(!QFileInfo(listPath).isFile())
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, listPath);
        }
        file->Clear();
        file->AddPart(listPath);
        if(file->Peek(0, static_cast<size_t>(MAGIC.size())) != MAGIC)
        {
            ThrowDamaged();
        }
    }
    NArchiveReaderPtr reader = NUnrealStoreParser(file).Parse();
    return reader;
}

}
