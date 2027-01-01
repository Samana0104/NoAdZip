#include "NBtrfsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockUnpacker.h"
#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NPieceSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAIN_TREE = 5;
constexpr quint64 FIRST_INODE = 256; // the top directory of each subvolume
constexpr quint8 INODE_ITEM = 1;
constexpr quint8 NAME_ITEM = 96;
constexpr quint8 EXTENT_ITEM = 108;
constexpr quint8 ROOT_ITEM = 132;
constexpr quint64 ANY = std::numeric_limits<quint64>::max();
constexpr unsigned INODE_BITS = 48;
constexpr quint64 INODE_MASK = (1ULL << INODE_BITS) - 1;
constexpr quint64 MAX_SUBVOLUMES = 0xFFFF;
constexpr quint64 EMPTY_DIRECTORY = MAX_SUBVOLUMES << INODE_BITS;
constexpr quint64 MAX_PACKED_SIZE = 1024 * 1024; // of one extent. The kernel makes at most 128 KB.

using NBlock = NBlockUnpacker::NBlock;

struct NExtentItem
{
    quint64 address = 0;
    quint64 packedSize = 0;
    quint64 unpackedSize = 0;
    quint64 start = 0; // where the data of the file starts in the extent
    quint64 size = 0;
    quint8 method = 0;
    QByteArray data; // stored in the tree
};

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

// LZO packs each sector alone. The size in front of a piece is never cut by the end of a sector.
[[nodiscard]] NBlock UnpackLzo(std::span<const quint8> packed, size_t maxSize, size_t sectorSize)
{
    constexpr size_t SIZE_FIELD = sizeof(quint32);
    if(packed.size() < SIZE_FIELD)
    {
        ThrowDamaged();
    }
    const size_t end = std::min<size_t>(packed.size(), qFromLittleEndian<quint32>(packed.data()));
    NBlock data;
    size_t pos = SIZE_FIELD;
    while(pos + SIZE_FIELD <= end && data.size() < maxSize)
    {
        const size_t left = sectorSize - pos % sectorSize;
        if(left < SIZE_FIELD)
        {
            pos += left;
            continue;
        }
        const size_t size = qFromLittleEndian<quint32>(packed.data() + pos);
        pos += SIZE_FIELD;
        if(size > packed.size() - pos)
        {
            ThrowDamaged();
        }
        const NBlock part = NBlockUnpacker::Unpack(NBlockMethod::LZO, packed.subspan(pos, size), sectorSize);
        data.insert(data.end(), part.begin(), part.end());
        pos += size;
    }
    data.resize(std::min(data.size(), maxSize));
    return data;
}

[[nodiscard]] NBlock UnpackExtent(const NExtentItem& extent, const QByteArray& packed, size_t sectorSize)
{
    constexpr quint8 STORED = 0;
    constexpr quint8 ZLIB = 1;
    constexpr quint8 LZO = 2;
    constexpr quint8 ZSTD = 3;
    if(extent.unpackedSize > MAX_PACKED_SIZE)
    {
        ThrowDamaged();
    }
    const size_t size = static_cast<size_t>(extent.unpackedSize);
    NBlock data;
    switch(extent.method)
    {
    case STORED:
        data = NBlockUnpacker::Unpack(NBlockMethod::STORED, ToSpan(packed), size);
        break;
    case ZLIB:
        data = NBlockUnpacker::Unpack(NBlockMethod::ZLIB, ToSpan(packed), size);
        break;
    case LZO:
        data = UnpackLzo(ToSpan(packed), size, sectorSize);
        break;
    case ZSTD:
        data = NBlockUnpacker::Unpack(NBlockMethod::ZSTD, ToSpan(packed), size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("Btrfs"));
    }
    const size_t start = static_cast<size_t>(std::min<quint64>(extent.start, data.size()));
    data.erase(data.begin(), data.begin() + static_cast<ptrdiff_t>(start));
    return data;
}

// Returns nullopt for a hole.
[[nodiscard]] std::optional<NExtentItem> ReadExtent(const QByteArray& data)
{
    constexpr quint8 IN_TREE = 0;
    constexpr quint8 NORMAL = 1;
    NByteParser parser(data);
    parser.Skip(sizeof(quint64));
    NExtentItem extent;
    extent.unpackedSize = parser.ReadLe64();
    extent.method = parser.ReadU8();
    const quint8 encryption = parser.ReadU8();
    const quint16 encoding = parser.ReadLe16();
    const quint8 type = parser.ReadU8();
    if(encryption != 0 || encoding != 0)
    {
        ThrowUnsupported(QStringLiteral("Btrfs encryption"));
    }
    if(type == IN_TREE)
    {
        extent.data = parser.ReadBytes(parser.GetLeft());
        extent.size = extent.unpackedSize;
        return extent;
    }
    extent.address = parser.ReadLe64();
    extent.packedSize = parser.ReadLe64();
    extent.start = parser.ReadLe64();
    extent.size = parser.ReadLe64();
    return type == NORMAL && extent.address != 0 ? std::optional(extent) : std::nullopt;
}

}

NBtrfsVolume::NBtrfsVolume(NFileReaderPtr file)
    : store(std::move(file))
{
    if(AddSubvolume(MAIN_TREE) != FIRST_INODE)
    {
        ThrowDamaged();
    }
}

bool NBtrfsVolume::IsMatch(const NFileReader& file)
{
    constexpr quint64 MAGIC_OFFSET = 0x10040;
    const bool isMatch = file.Peek(MAGIC_OFFSET, 8) == QByteArrayLiteral("_BHRfS_M");
    return isMatch;
}

quint64 NBtrfsVolume::GetRoot() const
{
    return FIRST_INODE;
}

quint64 NBtrfsVolume::AddSubvolume(quint64 id)
{
    const std::optional<NBtrfsStore::NRoot> root = this->store.FindRoot(id);
    if(!root)
    {
        ThrowDamaged();
    }
    if(this->subvolumes.size() == MAX_SUBVOLUMES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->subvolumes.push_back({ id, *root });
    return (static_cast<quint64>(this->subvolumes.size() - 1) << INODE_BITS) | FIRST_INODE;
}

NBtrfsVolume::NPlace NBtrfsVolume::FindPlace(quint64 id) const
{
    return { this->subvolumes.at(id >> INODE_BITS), id & INODE_MASK };
}

std::optional<NVolume::NNode> NBtrfsVolume::ReadNode(quint64 id)
{
    std::optional<NNode> node;
    if(id >= EMPTY_DIRECTORY)
    {
        node.emplace().entry.isDirectory = true;
        return node;
    }
    const NPlace place = FindPlace(id);
    NByteParser parser(this->store.Find(place.subvolume.root, { place.inode, INODE_ITEM, 0 }));
    parser.Seek(16);
    const quint64 size = parser.ReadLe64();
    parser.Seek(40);
    const quint32 linkCount = parser.ReadLe32();
    parser.Seek(52);
    const quint32 mode = parser.ReadLe32();
    parser.Seek(136);
    const qint64 seconds = static_cast<qint64>(parser.ReadLe64());
    node = MakeNode(mode, size, seconds, linkCount);
    return node;
}

std::vector<NVolume::NName> NBtrfsVolume::ReadNames(quint64 id)
{
    std::vector<NName> names;
    if(id >= EMPTY_DIRECTORY)
    {
        return names;
    }
    const NSubvolume subvolume = FindPlace(id).subvolume; // a copy, because the list can grow
    const quint64 inode = id & INODE_MASK;
    this->store.Search(subvolume.root, { inode, NAME_ITEM, 0 }, { inode, NAME_ITEM, ANY }, [&](const NBtrfsStore::NKey&, const QByteArray& data)
                       {
                           NByteParser parser(data);
                           const quint64 child = parser.ReadLe64();
                           const quint8 type = parser.ReadU8();
                           parser.Skip(2 * sizeof(quint64) + sizeof(quint16)); // the rest of the key, the transaction, and a size
                           const quint16 nameSize = parser.ReadLe16();
                           parser.Skip(1);
                           NName name;
                           name.name = NNameDecoder::Decode(parser.ReadBytes(nameSize));
                           if(type == ROOT_ITEM)
                           {
                               name.id = this->store.IsChildRoot(subvolume.id, child) ? AddSubvolume(child) : EMPTY_DIRECTORY + this->emptyCount++;
                           }
                           else
                           {
                               if(child > INODE_MASK)
                               {
                                   ThrowDamaged();
                               }
                               name.id = (id & ~INODE_MASK) | child;
                           }
                           names.push_back(std::move(name));
                       });
    return names;
}

NSourcePtr NBtrfsVolume::OpenData(quint64 id) const
{
    constexpr quint64 SIZE_OFFSET = 16;
    const NPlace place = FindPlace(id);
    NByteParser inode(this->store.Find(place.subvolume.root, { place.inode, INODE_ITEM, 0 }));
    inode.Seek(SIZE_OFFSET);
    const quint64 fileSize = inode.ReadLe64();

    auto extents = std::make_shared<std::vector<NExtentItem>>(); // one for each piece
    std::vector<NFilePiece> pieces;
    quint64 position = 0;
    const auto add = [&](const NFilePiece& piece, NExtentItem extent)
    {
        if(piece.size > 0)
        {
            pieces.push_back(piece);
            extents->push_back(std::move(extent));
            position += piece.size;
        }
    };
    this->store.Search(place.subvolume.root, { place.inode, EXTENT_ITEM, 0 }, { place.inode, EXTENT_ITEM, ANY }, [&](const NBtrfsStore::NKey& key, const QByteArray& data)
                       {
                           std::optional<NExtentItem> extent = ReadExtent(data);
                           if(!extent || key.offset >= fileSize)
                           {
                               return;
                           }
                           if(key.offset < position)
                           {
                               ThrowDamaged();
                           }
                           add({ key.offset - position, std::nullopt, false }, {});
                           NFilePiece piece;
                           piece.size = std::min(extent->size, fileSize - key.offset);
                           piece.isPacked = extent->method != 0 || extent->address == 0;
                           if(!piece.isPacked)
                           {
                               if(extent->start > extent->packedSize || piece.size > extent->packedSize - extent->start)
                               {
                                   ThrowDamaged();
                               }
                               piece.offset = this->store.GetOffset(extent->address, extent->packedSize) + extent->start;
                           }
                           else if(piece.size > MAX_PACKED_SIZE)
                           {
                               ThrowDamaged();
                           }
                           add(piece, std::move(*extent));
                       });
    add({ fileSize - position, std::nullopt, false }, {});

    NSourcePtr source = NPieceSource::Open(this->store.GetFile(), std::move(pieces), [this, extents](size_t index)
                                           {
                                               const NExtentItem& extent = extents->at(index);
                                               QByteArray packed = extent.data;
                                               if(extent.address != 0)
                                               {
                                                   if(extent.packedSize > MAX_PACKED_SIZE)
                                                   {
                                                       ThrowDamaged();
                                                   }
                                                   packed = this->store.GetFile()->ReadBlock(this->store.GetOffset(extent.address, extent.packedSize), extent.packedSize);
                                               }
                                               NBlock block = UnpackExtent(extent, packed, static_cast<size_t>(this->store.GetSectorSize()));
                                               return block;
                                           });
    return source;
}

}
