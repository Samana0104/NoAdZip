#include "NApfsFormat.h"

#include <QSet>

#include "NApfsKeys.h"
#include "NAppleFile.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NRunSource.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"
#include "NVolumeTree.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 32;             // of each object
constexpr quint32 CONTAINER_MAGIC = 0x4253584E; // "NXSB"
constexpr quint32 VOLUME_MAGIC = 0x42535041;    // "APSB"
constexpr quint64 MIN_BLOCK_SIZE = 4096;
constexpr quint64 MAX_BLOCK_SIZE = 65536;
constexpr quint64 ROOT = 2;

// The checksum at the start of each object: Fletcher's, over 32 bit words
bool HasGoodChecksum(const QByteArray& block)
{
    constexpr quint64 MODULUS = 0xFFFFFFFF;
    NByteParser parser(block);
    const quint64 expected = parser.ReadLe64();
    quint64 low = 0;
    quint64 high = 0;
    while(parser.GetLeft() >= sizeof(quint32))
    {
        low = (low + parser.ReadLe32()) % MODULUS;
        high = (high + low) % MODULUS;
    }
    const quint64 first = MODULUS - (low + high) % MODULUS;
    const quint64 second = MODULUS - (low + first) % MODULUS;
    return expected == (second << 32 | first);
}

// One container can hold several volumes.
class NApfsParser final
{
public:
    explicit NApfsParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    NArchiveReaderPtr Parse()
    {
        constexpr quint64 INCOMPATIBLE_FUSION = 0x100;
        constexpr quint64 VOLUME_LIST_POS = 184;
        constexpr quint32 MAX_VOLUMES = 100;
        constexpr quint64 UUID_POS = 72;
        constexpr quint64 KEY_BAG_POS = 1296;
        NByteParser header(ReadNewestHeader());
        header.Seek(KEY_BAG_POS);
        const quint64 keyBlock = header.ReadLe64();
        const quint64 keyBlockCount = header.ReadLe64();
        header.Seek(UUID_POS);
        const QByteArray uuid = header.ReadBytes(NApfsKeys::UUID_SIZE);
        const quint64 maxBlocks = this->file->GetSize() / this->blockSize;
        if(keyBlock > maxBlocks || keyBlockCount > maxBlocks)
        {
            ThrowDamaged();
        }
        this->keys.emplace(this->file, uuid, NExtent{ keyBlock * this->blockSize, keyBlockCount * this->blockSize });
        header.Seek(64);
        if((header.ReadLe64() & INCOMPATIBLE_FUSION) != 0)
        {
            ThrowUnsupported(QStringLiteral("APFS Fusion"));
        }
        header.Seek(160);
        const NObjectMap objects = ReadObjectMap(header.ReadLe64());
        header.Seek(VOLUME_LIST_POS - sizeof(quint32));
        const quint32 count = std::min(header.ReadLe32(), MAX_VOLUMES);
        std::vector<QByteArray> volumes;
        for(quint32 index = 0; index < count; index++)
        {
            const quint64 id = header.ReadLe64();
            if(id != 0)
            {
                volumes.push_back(ReadObject(FindObject(objects, id).block, nullptr));
            }
        }

        auto reader = std::make_unique<NPackedReader>();
        std::optional<NArchiveError> error; // of the last volume that cannot be read
        qsizetype readCount = 0;
        QSet<QString> names;
        for(const QByteArray& volume : volumes)
        {
            QString prefix;
            if(volumes.size() > 1)
            {
                constexpr qsizetype NAME_POS = 704;
                constexpr qsizetype NAME_SIZE = 256;
                const QByteArray name = volume.mid(NAME_POS, NAME_SIZE);
                prefix = QString::fromUtf8(name.first(name.indexOf('\0') < 0 ? name.size() : name.indexOf('\0'))).replace(QLatin1Char('/'), QLatin1Char(':'));
                while(prefix.isEmpty() || names.contains(prefix))
                {
                    prefix += QLatin1Char('_');
                }
                names.insert(prefix);
                prefix += QLatin1Char('/');
            }
            try
            {
                NVolume(*this, volume).AddTo(*reader, prefix);
                readCount++;
            }
            catch(const NArchiveError& volumeError)
            {
                if(volumeError.GetKind() != NArchiveErrorKind::UNSUPPORTED)
                {
                    throw;
                }
                error = volumeError;
            }
        }
        if(error && readCount == 0)
        {
            throw *error;
        }
        if(error)
        {
            reader->SetListError(*error);
        }
        return reader;
    }

private:
    // The newest place of each object
    struct NPlace
    {
        quint64 transaction = 0;
        quint64 block = 0;
        bool isEncrypted = false;
        bool hasHeader = true; // nodes of sealed volumes have none, and so no checksum
    };
    using NObjectMap = QHash<quint64, NPlace>;
    using NVisit = std::function<void(const QByteArray& key, const QByteArray& value)>;

    // cipher: nullptr if the object is not encrypted
    QByteArray ReadObject(quint64 block, const NSectorCipher* cipher, bool hasHeader = true) const
    {
        if(block > this->file->GetSize() / this->blockSize)
        {
            ThrowDamaged();
        }
        QByteArray data = this->file->ReadBlock(block * this->blockSize, this->blockSize);
        if(cipher)
        {
            cipher->Decrypt(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()), block * (this->blockSize / NSectorCipher::SECTOR_SIZE));
        }
        if(hasHeader && !HasGoodChecksum(data))
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        return data;
    }

    // Each change of the volume writes a new header to an area for them. Block 0 only has a copy that can be old.
    QByteArray ReadNewestHeader()
    {
        constexpr quint32 AREA_IS_TREE = 0x80000000;
        constexpr quint32 MAX_AREA = 65536;
        constexpr quint64 TRANSACTION_POS = 16;
        NByteParser first(this->file->ReadBlock(0, MIN_BLOCK_SIZE));
        first.Seek(HEADER_SIZE + sizeof(quint32));
        this->blockSize = first.ReadLe32();
        if(!std::has_single_bit(this->blockSize) || this->blockSize < MIN_BLOCK_SIZE || this->blockSize > MAX_BLOCK_SIZE)
        {
            ThrowDamaged();
        }
        first.Seek(104);
        const quint32 count = first.ReadLe32();
        first.Seek(112);
        const quint64 start = first.ReadLe64();
        QByteArray newest;
        quint64 newestTransaction = 0;
        if((count & AREA_IS_TREE) == 0 && count <= MAX_AREA && start < this->file->GetSize() / this->blockSize)
        {
            for(quint32 index = 0; index < count; index++)
            {
                const QByteArray block = this->file->Peek((start + index) * this->blockSize, this->blockSize);
                NByteParser parser(block);
                if(block.size() < static_cast<qsizetype>(this->blockSize))
                {
                    break;
                }
                parser.Seek(TRANSACTION_POS);
                const quint64 transaction = parser.ReadLe64();
                parser.Seek(HEADER_SIZE);
                if(parser.ReadLe32() == CONTAINER_MAGIC && transaction > newestTransaction && HasGoodChecksum(block))
                {
                    newest = block;
                    newestTransaction = transaction;
                }
            }
        }
        if(newest.isEmpty())
        {
            newest = ReadObject(0, nullptr);
        }
        return newest;
    }

    NObjectMap ReadObjectMap(quint64 block) const
    {
        constexpr quint64 TREE_POS = 48;
        constexpr quint32 FLAG_DELETED = 1;
        constexpr quint32 FLAG_ENCRYPTED = 4;
        constexpr quint32 FLAG_NO_HEADER = 8;
        NByteParser header(ReadObject(block, nullptr));
        header.Seek(TREE_POS);
        NObjectMap objects;
        ReadTree(header.ReadLe64(), nullptr, nullptr, [&objects](const QByteArray& key, const QByteArray& value)
                 {
                     NByteParser keyFields(key);
                     const quint64 id = keyFields.ReadLe64();
                     const quint64 transaction = keyFields.ReadLe64();
                     NByteParser fields(value);
                     const quint32 flags = fields.ReadLe32();
                     fields.Skip(sizeof(quint32));
                     NPlace& place = objects[id];
                     if((flags & FLAG_DELETED) == 0 && transaction >= place.transaction)
                     {
                         place = { transaction, fields.ReadLe64(), (flags & FLAG_ENCRYPTED) != 0, (flags & FLAG_NO_HEADER) == 0 };
                     }
                 });
        return objects;
    }

    static NPlace FindObject(const NObjectMap& objects, quint64 id)
    {
        const auto place = objects.constFind(id);
        if(place == objects.cend() || place->block == 0)
        {
            ThrowDamaged();
        }
        return *place;
    }

    // Visits all leaves of a B-tree. objects: where the nodes are, or nullptr if the tree says it directly
    // cipher: for the encrypted nodes, or nullptr
    void ReadTree(quint64 root, const NObjectMap* objects, const NSectorCipher* cipher, const NVisit& visit) const
    {
        QSet<quint64> visited;
        ReadNode(root, objects, cipher, visit, visited);
    }

    void ReadNode(quint64 id, const NObjectMap* objects, const NSectorCipher* cipher, const NVisit& visit, QSet<quint64>& visited) const
    {
        constexpr quint16 FLAG_ROOT = 1;
        constexpr quint16 FLAG_LEAF = 2;
        constexpr quint16 FLAG_FIXED_SIZE = 4;
        constexpr quint64 DATA_POS = 56;
        constexpr quint64 ROOT_INFO_SIZE = 40;
        constexpr quint16 NO_VALUE = 0xFFFF;
        const NPlace place = objects ? FindObject(*objects, id) : NPlace{ 0, id };
        const qsizetype oldCount = visited.size();
        visited.insert(place.block);
        if(visited.size() == oldCount)
        {
            ThrowDamaged();
        }
        const QByteArray data = ReadObject(place.block, place.isEncrypted ? cipher : nullptr, place.hasHeader);
        NByteParser parser(data);
        parser.Seek(HEADER_SIZE);
        const quint16 flags = parser.ReadLe16();
        const quint16 level = parser.ReadLe16();
        const quint32 count = parser.ReadLe32();
        const quint64 tableStart = DATA_POS + parser.ReadLe16();
        const quint64 keyStart = tableStart + parser.ReadLe16();
        const quint64 valueEnd = this->blockSize - ((flags & FLAG_ROOT) != 0 ? ROOT_INFO_SIZE : 0);
        const bool isLeaf = (flags & FLAG_LEAF) != 0;
        const bool isFixed = (flags & FLAG_FIXED_SIZE) != 0;
        if(isLeaf != (level == 0))
        {
            ThrowDamaged();
        }
        parser.Seek(tableStart);
        for(quint32 index = 0; index < count; index++)
        {
            const quint64 keyPos = keyStart + parser.ReadLe16();
            quint64 keySize = 2 * sizeof(quint64); // only the object maps have fixed sizes
            if(!isFixed)
            {
                keySize = parser.ReadLe16();
            }
            const quint16 valueOffset = parser.ReadLe16();
            quint64 valueSize = isLeaf ? 2 * sizeof(quint64) : sizeof(quint64);
            if(!isFixed)
            {
                valueSize = parser.ReadLe16();
            }
            if(valueOffset == NO_VALUE || valueOffset > valueEnd || valueSize > valueOffset || keyPos + keySize > this->blockSize)
            {
                if(isLeaf && valueOffset == NO_VALUE)
                {
                    continue;
                }
                ThrowDamaged();
            }
            const QByteArray value = data.mid(static_cast<qsizetype>(valueEnd - valueOffset), static_cast<qsizetype>(valueSize));
            if(isLeaf)
            {
                visit(data.mid(static_cast<qsizetype>(keyPos), static_cast<qsizetype>(keySize)), value);
            }
            else
            {
                const quint64 child = NByteParser(value).ReadLe64();
                ReadNode(child, objects, cipher, visit, visited);
            }
        }
    }

    // The files of one volume
    class NVolume final
    {
    public:
        NVolume(const NApfsParser& container, const QByteArray& header)
            : container(container)
        {
            constexpr quint64 INCOMPATIBLE_CASE_INSENSITIVE = 0x1;
            constexpr quint64 INCOMPATIBLE_NORMALIZED = 0x8;
            constexpr quint64 INCOMPATIBLE_SEALED = 0x20;
            constexpr quint64 FLAG_UNENCRYPTED = 1;
            NByteParser parser(header);
            parser.Seek(HEADER_SIZE);
            if(parser.ReadLe32() != VOLUME_MAGIC)
            {
                ThrowDamaged();
            }
            parser.Seek(56);
            const quint64 incompatible = parser.ReadLe64();
            this->hasHashedNames = (incompatible & (INCOMPATIBLE_CASE_INSENSITIVE | INCOMPATIBLE_NORMALIZED)) != 0;
            parser.Seek(128);
            this->objectMap = parser.ReadLe64();
            this->rootTree = parser.ReadLe64();
            if((incompatible & INCOMPATIBLE_SEALED) != 0)
            {
                parser.Seek(1032);
                this->extentTree = parser.ReadLe64();
            }
            parser.Seek(240);
            const QByteArray uuid = parser.ReadBytes(NApfsKeys::UUID_SIZE);
            parser.Seek(264);
            if((parser.ReadLe64() & FLAG_UNENCRYPTED) == 0)
            {
                this->cipher = container.keys->Unlock(uuid, container.blockSize);
            }
        }

        void AddTo(NPackedReader& reader, const QString& prefix)
        {
            const NObjectMap objects = this->container.ReadObjectMap(this->objectMap);
            this->container.ReadTree(this->rootTree, &objects, this->cipher.get(), [this](const QByteArray& key, const QByteArray& value)
                                     {
                                         ReadRecord(key, value);
                                     });
            if(this->extentTree != 0)
            {
                this->container.ReadTree(this->extentTree, nullptr, nullptr, [this](const QByteArray& key, const QByteArray& value)
                                         {
                                             NByteParser keyFields(key);
                                             NByteParser fields(value);
                                             const quint64 id = keyFields.ReadLe64();
                                             AddPiece(id, keyFields, fields, false);
                                         });
            }
            for(auto [id, file] : this->files.asKeyValueRange())
            {
                AddFile(id, file);
            }
            this->tree.AddTo(reader, ROOT, prefix);
        }

    private:
        // A part of a file
        struct NPiece
        {
            quint64 position = 0; // in the file
            NDataRun run;
            quint64 firstSector = 0; // for the encryption. This does not change if the data is moved.
        };

        struct NFile
        {
            bool isKnown = false;
            quint64 dataId = 0; // the extents have another number than the file, because copies can share them
            quint64 size = 0;
            quint64 modified = 0;
            quint16 mode = 0;
            quint32 flags = 0;
            QByteArray linkTarget;
            QByteArray packed;      // the attribute of a packed file
            quint64 resourceId = 0; // the extents of the resource fork
            quint64 resourceSize = 0;
            QByteArray resource; // the resource fork, if it is small
        };

        void ReadRecord(const QByteArray& key, const QByteArray& value)
        {
            constexpr quint64 ID_MASK = (1ULL << 60) - 1;
            constexpr quint64 KIND_FILE = 3;
            constexpr quint64 KIND_ATTRIBUTE = 4;
            constexpr quint64 KIND_EXTENT = 8;
            constexpr quint64 KIND_NAME = 9;
            NByteParser keyFields(key);
            NByteParser fields(value);
            const quint64 idAndKind = keyFields.ReadLe64();
            const quint64 id = idAndKind & ID_MASK;
            switch(idAndKind >> 60)
            {
            case KIND_FILE:
                ReadFile(this->files[id], fields);
                break;
            case KIND_ATTRIBUTE:
                ReadAttribute(this->files[id], keyFields, fields);
                break;
            case KIND_EXTENT:
                AddPiece(id, keyFields, fields, true);
                break;
            case KIND_NAME:
            {
                constexpr quint32 HASHED_SIZE_MASK = 0x3FF;
                const quint32 nameSize = this->hasHashedNames ? keyFields.ReadLe32() & HASHED_SIZE_MASK : keyFields.ReadLe16();
                const QByteArray name = keyFields.ReadBytes(nameSize);
                this->tree.AddName(id, fields.ReadLe64(), QString::fromUtf8(name.first(qstrnlen(name.constData(), static_cast<size_t>(name.size())))).normalized(QString::NormalizationForm_C));
                break;
            }
            default:
                break;
            }
        }

        // hasNumber: the number for the encryption follows. Otherwise it is the one of the block.
        void AddPiece(quint64 id, NByteParser& key, NByteParser& fields, bool hasNumber)
        {
            constexpr quint64 SIZE_MASK = (1ULL << 56) - 1;
            const quint64 position = key.ReadLe64();
            const quint64 size = fields.ReadLe64() & SIZE_MASK;
            const quint64 block = fields.ReadLe64();
            const quint64 number = hasNumber && this->cipher ? fields.ReadLe64() : block;
            NDataRun run{ std::nullopt, size };
            if(block > this->container.file->GetSize() / this->container.blockSize)
            {
                ThrowDamaged();
            }
            if(block != 0)
            {
                run.offset = block * this->container.blockSize;
            }
            this->extents[id].push_back({ position, run, number * (this->container.blockSize / NSectorCipher::SECTOR_SIZE) });
        }

        static void ReadFile(NFile& file, NByteParser& fields)
        {
            constexpr quint64 FIELDS_POS = 92;
            constexpr quint8 FIELD_DATA_SIZE = 8;
            constexpr quint64 ALIGNMENT = 8;
            file.isKnown = true;
            fields.Seek(8);
            file.dataId = fields.ReadLe64();
            fields.Seek(24);
            file.modified = fields.ReadLe64();
            fields.Seek(68);
            file.flags = fields.ReadLe32();
            fields.Seek(80);
            file.mode = fields.ReadLe16();
            fields.Seek(FIELDS_POS);
            if(fields.GetLeft() < sizeof(quint32))
            {
                return;
            }
            const quint16 count = fields.ReadLe16();
            fields.Skip(sizeof(quint16));
            quint64 dataPos = fields.GetPos() + count * sizeof(quint32);
            for(quint16 index = 0; index < count; index++)
            {
                const quint8 kind = fields.ReadU8();
                fields.Skip(1);
                const quint16 size = fields.ReadLe16();
                const quint64 next = fields.GetPos();
                if(kind == FIELD_DATA_SIZE)
                {
                    fields.Seek(dataPos);
                    file.size = fields.ReadLe64();
                    fields.Seek(next);
                }
                dataPos += (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
            }
        }

        static void ReadAttribute(NFile& file, NByteParser& key, NByteParser& fields)
        {
            constexpr quint16 FLAG_IN_EXTENTS = 1;
            const QByteArray name = key.ReadBytes(key.ReadLe16());
            const quint16 flags = fields.ReadLe16();
            const QByteArray data = fields.ReadBytes(fields.ReadLe16());
            const bool isInExtents = (flags & FLAG_IN_EXTENTS) != 0;
            if(name.startsWith("com.apple.fs.symlink") && !isInExtents)
            {
                file.linkTarget = data.first(qstrnlen(data.constData(), static_cast<size_t>(data.size())));
            }
            else if(name.startsWith(NAppleFile::ATTRIBUTE_NAME) && !isInExtents)
            {
                file.packed = data;
            }
            else if(name.startsWith("com.apple.ResourceFork") && isInExtents)
            {
                NByteParser stream(data);
                file.resourceId = stream.ReadLe64();
                file.resourceSize = stream.ReadLe64();
            }
            else if(name.startsWith("com.apple.ResourceFork"))
            {
                file.resource = data;
            }
        }

        std::vector<NPiece> GetPieces(quint64 id) const
        {
            std::vector<NPiece> pieces = this->extents.value(id);
            std::ranges::sort(pieces, {}, &NPiece::position);
            return pieces;
        }

        // The decrypted data of a file on an encrypted volume
        NFileReaderPtr Decrypt(quint64 id, quint64 size) const
        {
            [[maybe_unused]] const std::vector<NDataRun> checked = GetRuns(id, size);
            const auto pieces = std::make_shared<const std::vector<NPiece>>(GetPieces(id));
            const auto read = [file = this->container.file, volumeCipher = this->cipher, pieces, size](quint64 offset, quint8* out, size_t wanted)
            {
                constexpr quint64 SECTOR = NSectorCipher::SECTOR_SIZE;
                const size_t total = static_cast<size_t>(std::min<quint64>(wanted, size - std::min(offset, size)));
                std::memset(out, 0, total);
                const quint64 end = offset + total;
                for(auto piece = std::ranges::upper_bound(*pieces, offset, {}, [](const NPiece& item)
                                                          {
                                                              return item.position + item.run.size;
                                                          });
                    piece != pieces->end() && piece->position < end; ++piece)
                {
                    if(!piece->run.offset)
                    {
                        continue;
                    }
                    const quint64 first = std::max(offset, piece->position);
                    const quint64 last = std::min(end, piece->position + piece->run.size);
                    const quint64 firstSector = (first - piece->position) / SECTOR;
                    const quint64 sectorCount = (last - piece->position + SECTOR - 1) / SECTOR - firstSector;
                    std::vector<quint8> sectors(static_cast<size_t>(sectorCount * SECTOR));
                    if(file->ReadAt(*piece->run.offset + firstSector * SECTOR, sectors.data(), sectors.size()) != sectors.size())
                    {
                        ThrowDamaged();
                    }
                    volumeCipher->Decrypt(sectors.data(), sectors.size(), piece->firstSector + firstSector);
                    std::memcpy(out + (first - offset), sectors.data() + (first - piece->position - firstSector * SECTOR), static_cast<size_t>(last - first));
                }
                return total;
            };
            const auto view = std::make_shared<NFileReader>(this->container.file, size, read);
            return view;
        }

        // The pieces of a file in the right order, with holes for what is missing
        std::vector<NDataRun> GetRuns(quint64 id, quint64 size) const
        {
            const std::vector<NPiece> pieces = GetPieces(id);
            std::vector<NDataRun> runs;
            quint64 end = 0;
            for(const auto& [position, run, firstSector] : pieces)
            {
                if(position < end || run.size > std::numeric_limits<quint64>::max() - position)
                {
                    ThrowDamaged();
                }
                runs.push_back({ std::nullopt, position - end });
                runs.push_back(run);
                end = position + run.size;
            }
            runs.push_back({ std::nullopt, size > end ? size - end : 0 });
            NRunSource::Cut(runs, size);
            return runs;
        }

        void AddFile(quint64 id, const NFile& file)
        {
            constexpr qint64 NANOSECONDS_PER_MS = 1000 * 1000;
            if(!file.isKnown)
            {
                return;
            }
            NVolumeTree::NNode& node = this->tree.GetNode(id);
            const NUnixMode mode(file.mode);
            node.entry.modified = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(file.modified) / NANOSECONDS_PER_MS);
            node.entry.isDirectory = mode.IsDirectory();
            node.entry.isExecutable = mode.IsExecutable();
            if(mode.IsSymLink())
            {
                node.entry.linkTarget = QString::fromUtf8(file.linkTarget);
            }
            else if(mode.IsFile() && (file.flags & NAppleFile::PACKED_FLAG) != 0 && !file.packed.isEmpty())
            {
                node.entry.size = static_cast<qint64>(NAppleFile::GetSize(file.packed));
                const NFileReaderPtr decrypted = this->cipher && file.resource.isEmpty() ? Decrypt(file.resourceId, file.resourceSize) : nullptr;
                node.open = [container = this->container.file, attribute = file.packed, runs = GetRuns(file.resourceId, file.resourceSize), small = file.resource, decrypted]
                {
                    NFileReaderPtr view = decrypted;
                    if(!view && small.isEmpty())
                    {
                        std::vector<NExtent> places;
                        for(const NDataRun& run : runs)
                        {
                            places.push_back({ run.offset.value_or(0), run.size });
                        }
                        view = std::make_shared<NFileReader>(container, places);
                    }
                    else if(!view)
                    {
                        view = std::make_shared<NFileReader>(container, static_cast<quint64>(small.size()), [small](quint64 offset, quint8* out, size_t size)
                                                             {
                                                                 const quint64 total = static_cast<quint64>(small.size());
                                                                 const size_t count = static_cast<size_t>(std::min<quint64>(size, total - std::min(offset, total)));
                                                                 std::memcpy(out, small.constData() + std::min(offset, total), count);
                                                                 return count;
                                                             });
                    }
                    NSourcePtr source = NAppleFile::Open(attribute, view);
                    return source;
                };
            }
            else if(mode.IsFile())
            {
                node.entry.size = static_cast<qint64>(file.size);
                if(file.size > 0 && this->cipher)
                {
                    node.open = [view = Decrypt(file.dataId, file.size), size = file.size]
                    {
                        NSourcePtr source = std::make_unique<NFileSource>(view, 0, size);
                        return source;
                    };
                }
                else if(file.size > 0)
                {
                    node.open = [container = this->container.file, runs = GetRuns(file.dataId, file.size)]
                    {
                        NSourcePtr source = std::make_unique<NRunSource>(container, runs);
                        return source;
                    };
                }
            }
        }

        const NApfsParser& container;
        bool hasHashedNames = false;
        quint64 objectMap = 0;
        quint64 rootTree = 0;
        quint64 extentTree = 0; // only on sealed volumes. Others keep the extents with the files.
        QHash<quint64, NFile> files;
        QHash<quint64, std::vector<NPiece>> extents;
        std::shared_ptr<const NSectorCipher> cipher; // nullptr if the volume is not encrypted
        NVolumeTree tree;
    };

    NFileReaderPtr file;
    quint64 blockSize = 0;
    std::optional<NApfsKeys> keys;
};

}

QStringList NApfsFormat::GetSuffixes() const
{
    return { QStringLiteral("apfs") };
}

bool NApfsFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(HEADER_SIZE, sizeof(quint32));
    return magic == "NXSB";
}

NArchiveReaderPtr NApfsFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NApfsParser(file).Parse();
    return reader;
}

}
