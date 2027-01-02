#include "NDolphinImage.h"

#include <QCryptographicHash>
#include <QFileInfo>

#include "NBlockImage.h"
#include "NBzip2Decoder.h"
#include "NDiscPadding.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NLzma2Decoder.h"
#include "NMemorySource.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView WIA_MAGIC{ "WIA\x01" };
constexpr QByteArrayView RVZ_MAGIC{ "RVZ\x01" };
constexpr QByteArrayView GCZ_MAGIC{ "\x01\xC0\x0B\xB1" };
constexpr QByteArrayView USB_MAGIC{ "WBFS" };
constexpr QByteArrayView SPARSE_MAGIC{ "CISO" };
constexpr quint32 MIN_SPARSE_BLOCK = 0x8000; // The images for the PSP have the same magic, but a small number there.
constexpr quint64 MAX_TABLE_SIZE = 256ULL * 1024 * 1024;

[[nodiscard]] bool IsSparse(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, 8);
    bool isSparse = false;
    if(head.size() == 8 && head.startsWith(SPARSE_MAGIC))
    {
        NByteParser parser(head);
        parser.Skip(4);
        const quint32 blockSize = parser.ReadLe32();
        isSparse = blockSize >= MIN_SPARSE_BLOCK && std::has_single_bit(blockSize);
    }
    return isSparse;
}

// WIA, and RVZ that came from it
class NWiaImage final
{
public:
    explicit NWiaImage(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] static NDolphinImage::NDisc Open(const NFileReaderPtr& file)
    {
        const auto image = std::make_shared<NWiaImage>(file);
        image->ReadTables();
        std::vector<NFileReaderPtr> views;
        for(const NRegion& region : image->regions)
        {
            views.push_back(OpenRegion(image, region));
        }
        NDolphinImage::NDisc disc;
        disc.data = std::make_shared<NFileReader>(file, image->discSize, [image, views](quint64 offset, quint8* out, size_t size)
                                                  {
                                                      const size_t done = image->ReadDisc(views, offset, out, size);
                                                      return done;
                                                  });
        for(const NPart& part : image->parts)
        {
            // The second half starts where the system on the disc ends.
            const NFileReaderPtr first = OpenRegion(image, part.regions.front());
            const NFileReaderPtr second = OpenRegion(image, part.regions.back());
            const quint64 firstSize = first->GetSize();
            disc.plainParts[part.start] = std::make_shared<NFileReader>(file, firstSize + second->GetSize(), [first, second, firstSize](quint64 offset, quint8* out, size_t size)
                                                                        {
                                                                            const size_t done = offset < firstSize ? first->ReadAt(offset, out, size) : second->ReadAt(offset - firstSize, out, size);
                                                                            return done;
                                                                        });
        }
        return disc;
    }

private:
    enum class NMethod : quint32
    {
        STORED = 0,
        PURGE = 1, // leaves out zeros
        BZIP2 = 2,
        LZMA = 3,
        LZMA2 = 4,
        ZSTD = 5
    };

    static constexpr quint64 FIRST_DATA = 0x80; // the bytes before are in the header
    static constexpr quint64 SECTOR_SIZE = 0x8000;
    static constexpr quint64 PLAIN_SECTOR_SIZE = 0x7C00; // without the hashes of a Wii disc

    struct NRegion
    {
        quint64 start = 0;
        quint64 end = 0;
        quint32 firstGroup = 0;
        quint32 groupCount = 0;
        bool isPlainPart = false; // start and end count the plain data of a partition, and lists of changed hashes are in front of it
    };
    struct NPart
    {
        quint64 start = 0; // on the disc
        std::array<NRegion, 2> regions;
    };
    struct NGroup
    {
        quint64 offset = 0;
        quint32 size = 0;
        quint32 packedSize = 0; // with the padding still left out, or 0
        bool isCompressed = false;
    };

    void ReadTables()
    {
        constexpr quint64 HEADER_SIZE = 0x48;
        constexpr quint64 DISC_SIZE = 0xDC;
        constexpr quint64 REGION_SIZE = 0x18;
        constexpr quint32 WII = 2;
        constexpr quint32 IS_COMPRESSED = 0x80000000;
        constexpr quint64 MIN_CHUNK_SIZE = 0x8000;
        constexpr quint64 MAX_CHUNK_SIZE = 64ULL * 1024 * 1024;
        NByteParser header(this->file->ReadBlock(0, HEADER_SIZE + DISC_SIZE));
        this->isRvz = header.ReadBytes(4) == RVZ_MAGIC;
        header.Seek(0x24);
        this->discSize = header.ReadBe64();
        header.Seek(HEADER_SIZE);
        const quint32 discKind = header.ReadBe32();
        this->method = static_cast<NMethod>(header.ReadBe32());
        header.Skip(4);
        this->chunkSize = header.ReadBe32();
        this->firstBytes = header.ReadBytes(FIRST_DATA);
        const quint64 partCount = header.ReadBe32();
        const quint64 partSize = header.ReadBe32();
        const quint64 partOffset = header.ReadBe64();
        header.Seek(HEADER_SIZE + 0xB4);
        const quint64 regionCount = header.ReadBe32();
        const quint64 regionOffset = header.ReadBe64();
        const quint32 regionSize = header.ReadBe32();
        const quint64 groupCount = header.ReadBe32();
        const quint64 groupOffset = header.ReadBe64();
        const quint32 groupSize = header.ReadBe32();
        const quint8 propsSize = header.ReadU8();
        this->props = header.ReadBytes(7).left(propsSize);
        if(this->method > NMethod::ZSTD)
        {
            ThrowUnsupported(QStringLiteral("RVZ method %1").arg(static_cast<quint32>(this->method)));
        }
        if(this->chunkSize < MIN_CHUNK_SIZE || this->chunkSize > MAX_CHUNK_SIZE || this->chunkSize % SECTOR_SIZE != 0)
        {
            ThrowDamaged();
        }

        NByteParser regionTable(ReadTable({ regionOffset, regionSize }, regionCount * REGION_SIZE));
        for(quint64 index = 0; index < regionCount; index++)
        {
            NRegion region;
            region.start = regionTable.ReadBe64();
            const quint64 size = regionTable.ReadBe64();
            region.firstGroup = regionTable.ReadBe32();
            region.groupCount = regionTable.ReadBe32();
            if(region.start > this->discSize || size > this->discSize - region.start)
            {
                ThrowDamaged();
            }
            region.end = region.start + size;
            region.start -= region.start % SECTOR_SIZE; // the first bytes are there twice
            this->regions.push_back(region);
        }
        const quint64 itemSize = this->isRvz ? 12 : 8;
        NByteParser groupTable(ReadTable({ groupOffset, groupSize }, groupCount * itemSize));
        for(quint64 index = 0; index < groupCount; index++)
        {
            NGroup group;
            group.offset = static_cast<quint64>(groupTable.ReadBe32()) << 2;
            group.size = groupTable.ReadBe32();
            group.isCompressed = !this->isRvz || (group.size & IS_COMPRESSED) != 0;
            if(this->isRvz)
            {
                group.size &= ~IS_COMPRESSED;
                group.packedSize = groupTable.ReadBe32();
            }
            this->groups.push_back(group);
        }
        if(discKind == WII)
        {
            ReadParts(partOffset, partCount, partSize);
        }
    }

    void ReadParts(quint64 offset, quint64 count, quint64 itemSize)
    {
        constexpr quint64 KEY_SIZE = 16;
        constexpr quint64 MIN_ITEM_SIZE = 48;
        constexpr quint64 MAX_PARTS = 1024;
        if(count > MAX_PARTS || (count > 0 && itemSize < MIN_ITEM_SIZE) || itemSize > MAX_TABLE_SIZE)
        {
            ThrowDamaged();
        }
        for(quint64 index = 0; index < count; index++)
        {
            NByteParser item(this->file->ReadBlock(offset + index * itemSize, MIN_ITEM_SIZE));
            item.Skip(KEY_SIZE);
            NPart part;
            for(NRegion& region : part.regions)
            {
                const quint64 firstSector = item.ReadBe32();
                const quint64 sectorCount = item.ReadBe32();
                region.firstGroup = item.ReadBe32();
                region.groupCount = item.ReadBe32();
                region.end = sectorCount * PLAIN_SECTOR_SIZE;
                region.isPlainPart = true;
                if(&region == &part.regions.front())
                {
                    part.start = firstSector * SECTOR_SIZE;
                }
                if(sectorCount > this->discSize / SECTOR_SIZE)
                {
                    ThrowDamaged();
                }
            }
            this->parts.push_back(part);
        }
    }

    [[nodiscard]] static NFileReaderPtr OpenRegion(const std::shared_ptr<const NWiaImage>& image, const NRegion& region)
    {
        const quint64 blockSize = region.isPlainPart ? image->chunkSize / SECTOR_SIZE * PLAIN_SECTOR_SIZE : image->chunkSize;
        NFileReaderPtr view = NBlockImage::Open(image->file, region.end - region.start, blockSize, [image, region, blockSize](quint64 index)
                                                {
                                                    if(index >= region.groupCount || region.firstGroup + index >= image->groups.size())
                                                    {
                                                        ThrowDamaged();
                                                    }
                                                    const quint64 start = index * blockSize;
                                                    const size_t size = static_cast<size_t>(std::min(blockSize, region.end - region.start - start));
                                                    std::vector<quint8> block = image->LoadGroup(image->groups[static_cast<size_t>(region.firstGroup + index)], size, start, region.isPlainPart);
                                                    return block;
                                                });
        return view;
    }

    // views: of the regions, in the same order. What is between them is zero.
    [[nodiscard]] size_t ReadDisc(const std::vector<NFileReaderPtr>& views, quint64 offset, quint8* out, size_t size) const
    {
        size = static_cast<size_t>(std::min<quint64>(size, this->discSize - std::min(offset, this->discSize)));
        if(offset < FIRST_DATA)
        {
            size = std::min(size, static_cast<size_t>(FIRST_DATA - offset));
            std::copy_n(this->firstBytes.constData() + offset, size, out);
            return size;
        }
        quint64 next = this->discSize;
        for(size_t index = 0; index < views.size(); index++)
        {
            const NRegion& region = this->regions[index];
            if(offset >= region.start && offset < region.end)
            {
                const size_t done = views[index]->ReadAt(offset - region.start, out, static_cast<size_t>(std::min<quint64>(size, region.end - offset)));
                return done;
            }
            if(region.start > offset)
            {
                next = std::min(next, region.start);
            }
        }
        size = static_cast<size_t>(std::min<quint64>(size, next - offset));
        std::fill_n(out, size, quint8{ 0 });
        return size;
    }

    // The hashes that could not be made from the data come in front of it, in one list for each 64 sectors.
    [[nodiscard]] static size_t SkipHashLists(const std::vector<quint8>& data, size_t listCount, bool isAligned)
    {
        constexpr size_t ITEM_SIZE = 22;
        constexpr size_t ALIGNMENT = 4;
        size_t position = 0;
        for(size_t list = 0; list < listCount; list++)
        {
            if(data.size() - position < sizeof(quint16))
            {
                ThrowDamaged();
            }
            const size_t size = sizeof(quint16) + ITEM_SIZE * (size_t{ data[position] } << 8 | data[position + 1]);
            if(size > data.size() - position)
            {
                ThrowDamaged();
            }
            position += size;
        }
        if(isAligned)
        {
            position = std::min(data.size(), (position + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
        }
        return position;
    }

    [[nodiscard]] QByteArray ReadTable(const NExtent& data, quint64 size) const
    {
        if(size > MAX_TABLE_SIZE)
        {
            ThrowDamaged();
        }
        const std::vector<quint8> table = Unpack(data, static_cast<size_t>(size));
        if(table.size() < size)
        {
            ThrowDamaged();
        }
        return QByteArray(reinterpret_cast<const char*>(table.data()), static_cast<qsizetype>(size));
    }

    [[nodiscard]] std::vector<quint8> Unpack(const NExtent& data, size_t maxSize) const
    {
        NSourcePtr source = std::make_unique<NFileSource>(this->file, data.offset, data.size);
        switch(this->method)
        {
        case NMethod::STORED:
            break;
        case NMethod::PURGE:
            source = std::make_unique<NMemorySource>(UnpackPurged(data, maxSize));
            break;
        case NMethod::BZIP2:
            source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)));
            break;
        case NMethod::LZMA:
        {
            NByteParser parser(this->props);
            const NLzmaProps lzmaProps = NLzmaProps::FromByte(parser.ReadU8());
            const quint32 dictionarySize = parser.ReadLe32();
            source = std::make_unique<NLzmaDecoder>(MakeInput(std::move(source)), lzmaProps, dictionarySize, std::nullopt);
            break;
        }
        case NMethod::LZMA2:
            source = std::make_unique<NLzma2Decoder>(MakeInput(std::move(source)), NLzma2Decoder::GetDictionarySize(NByteParser(this->props).ReadU8()));
            break;
        case NMethod::ZSTD:
            source = std::make_unique<NZstdDecoder>(MakeInput(std::move(source)));
            break;
        }
        std::vector<quint8> out(maxSize);
        out.resize(source->ReadFully(out.data(), maxSize));
        return out;
    }

    // Pieces with their places, and a checksum at the end. skipped: bytes in front that only count for the checksum
    [[nodiscard]] QByteArray UnpackPurged(const NExtent& data, size_t size, size_t skipped = 0) const
    {
        constexpr quint64 HASH_SIZE = 20;
        if(data.size < HASH_SIZE + skipped)
        {
            ThrowDamaged();
        }
        const QByteArray packed = this->file->ReadBlock(data.offset, data.size);
        const QByteArray pieces = packed.chopped(HASH_SIZE);
        if(QCryptographicHash::hash(pieces, QCryptographicHash::Sha1) != packed.last(HASH_SIZE))
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        QByteArray out(static_cast<qsizetype>(size), '\0');
        NByteParser parser(pieces);
        parser.Skip(skipped);
        while(parser.GetLeft() > 0)
        {
            const quint32 offset = parser.ReadBe32();
            const quint32 count = parser.ReadBe32();
            if(offset > size || count > size - offset)
            {
                ThrowDamaged();
            }
            std::ranges::copy(parser.ReadBytes(count), out.begin() + offset);
        }
        return out;
    }

    // Puts the padding back. position: in the region
    [[nodiscard]] static std::vector<quint8> AddPadding(const std::vector<quint8>& packed, size_t size, quint64 position)
    {
        constexpr quint32 IS_PADDING = 0x80000000;
        NByteParser parser(QByteArray(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size())));
        std::vector<quint8> out;
        out.reserve(size);
        while(out.size() < size)
        {
            const quint32 kind = parser.ReadBe32();
            const size_t count = kind & ~IS_PADDING;
            if(count > size - out.size())
            {
                ThrowDamaged();
            }
            if(kind & IS_PADDING)
            {
                std::array<quint32, NDiscPadding::SEED_COUNT> seed{};
                std::ranges::generate(seed, [&parser]
                                      {
                                          const quint32 value = parser.ReadBe32();
                                          return value;
                                      });
                NDiscPadding padding(seed);
                padding.Skip(static_cast<size_t>((position + out.size()) % SECTOR_SIZE));
                out.resize(out.size() + count);
                padding.Read(std::span(out).last(count));
                continue;
            }
            const QByteArray bytes = parser.ReadBytes(count);
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
        return out;
    }

    // position: in the region
    [[nodiscard]] std::vector<quint8> LoadGroup(const NGroup& group, size_t size, quint64 position, bool isPlainPart) const
    {
        constexpr quint64 SECTORS_IN_LIST = 64;
        constexpr size_t MAX_LIST_SIZE = 2 + 22 * 0xFFFF;
        std::vector<quint8> data;
        if(group.size == 0)
        {
            data.resize(size);
            return data;
        }
        const size_t packedSize = group.packedSize > 0 ? group.packedSize : size;
        if(packedSize > this->chunkSize * 2)
        {
            ThrowDamaged();
        }
        const size_t listCount = isPlainPart ? static_cast<size_t>(std::max<quint64>(1, this->chunkSize / (SECTORS_IN_LIST * SECTOR_SIZE))) : 0;
        const size_t maxSize = packedSize + listCount * MAX_LIST_SIZE;
        const bool isPacked = group.isCompressed && this->method != NMethod::STORED;
        if(isPacked && this->method == NMethod::PURGE)
        {
            // Only the data behind the lists is packed.
            const QByteArray start = this->file->Peek(group.offset, std::min<size_t>(group.size, listCount * MAX_LIST_SIZE));
            const size_t skipped = listCount > 0 ? SkipHashLists(std::vector<quint8>(start.begin(), start.end()), listCount, true) : 0;
            const QByteArray plain = UnpackPurged({ group.offset, group.size }, packedSize, skipped);
            data.assign(plain.begin(), plain.end());
        }
        else
        {
            if(isPacked)
            {
                data = Unpack({ group.offset, group.size }, maxSize);
            }
            else
            {
                const QByteArray bytes = this->file->ReadBlock(group.offset, std::min<quint64>(group.size, maxSize));
                data.assign(bytes.begin(), bytes.end());
            }
            const size_t skipped = listCount > 0 ? SkipHashLists(data, listCount, !isPacked) : 0;
            data.erase(data.begin(), data.begin() + static_cast<ptrdiff_t>(skipped));
        }
        if(data.size() < packedSize)
        {
            ThrowDamaged();
        }
        data.resize(packedSize);
        if(group.packedSize > 0)
        {
            data = AddPadding(data, size, position);
        }
        return data;
    }

    NFileReaderPtr file;
    bool isRvz = false;
    quint64 discSize = 0;
    quint64 chunkSize = 0;
    NMethod method = NMethod::STORED;
    QByteArray props;
    QByteArray firstBytes;
    std::vector<NRegion> regions;
    std::vector<NPart> parts; // of a Wii disc
    std::vector<NGroup> groups;
};

[[nodiscard]] NFileReaderPtr OpenGcz(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 32;
    constexpr quint64 IS_STORED = 1ULL << 63;
    constexpr quint64 ITEM_SIZE = 12; // a place and a checksum
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(8);
    const quint64 packedSize = header.ReadLe64();
    const quint64 size = header.ReadLe64();
    const quint32 blockSize = header.ReadLe32();
    const quint64 blockCount = header.ReadLe32();
    if(blockSize == 0 || blockCount != (size + blockSize - 1) / blockSize || blockCount * ITEM_SIZE > MAX_TABLE_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray places = file->ReadBlock(HEADER_SIZE, blockCount * sizeof(quint64));
    const quint64 dataStart = HEADER_SIZE + blockCount * ITEM_SIZE;
    NFileReaderPtr disc = NBlockImage::Open(file, size, blockSize, [file, places, dataStart, blockCount, blockSize, packedSize](quint64 index)
                                            {
                                                NByteParser parser(places);
                                                parser.Seek(index * sizeof(quint64));
                                                const quint64 place = parser.ReadLe64();
                                                const quint64 start = place & ~IS_STORED;
                                                const quint64 end = index + 1 < blockCount ? parser.ReadLe64() & ~IS_STORED : packedSize;
                                                if(end < start || end - start > quint64{ blockSize } * 2)
                                                {
                                                    ThrowDamaged();
                                                }
                                                NSourcePtr source = std::make_unique<NFileSource>(file, dataStart + start, end - start);
                                                if(!(place & IS_STORED))
                                                {
                                                    source = NGamePack::OpenZlib(std::move(source));
                                                }
                                                std::vector<quint8> block(blockSize);
                                                block.resize(source->ReadFully(block.data(), block.size()));
                                                return block;
                                            });
    return disc;
}

// Leaves out the blocks that are zero.
[[nodiscard]] NFileReaderPtr OpenSparse(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 0x8000;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(4);
    const quint64 blockSize = header.ReadLe32();
    std::vector<std::optional<quint64>> places;
    quint64 position = HEADER_SIZE;
    size_t used = 0;
    while(header.GetLeft() > 0)
    {
        const bool isThere = header.ReadU8() != 0;
        places.push_back(isThere ? std::optional(position) : std::nullopt);
        if(isThere)
        {
            position += blockSize;
            used = places.size();
        }
    }
    const auto disc = std::make_shared<NFileReader>(file, used * blockSize, [file, places = std::move(places), blockSize](quint64 offset, quint8* out, size_t wanted)
                                                    {
                                                        const quint64 inside = offset % blockSize;
                                                        const size_t index = static_cast<size_t>(offset / blockSize);
                                                        const size_t count = static_cast<size_t>(std::min<quint64>(wanted, blockSize - inside));
                                                        if(index >= places.size())
                                                        {
                                                            return size_t{ 0 };
                                                        }
                                                        // The last block can be cut off.
                                                        const size_t done = places[index] ? file->ReadAt(*places[index] + inside, out, count) : 0;
                                                        std::fill(out + done, out + count, quint8{ 0 });
                                                        return count;
                                                    });
    return disc;
}

// The format of USB loaders, without the blocks that the game does not use. A file system for many discs, of which only the first is read
[[nodiscard]] NFileReaderPtr OpenUsb(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 COPY_SIZE = 0x100; // of the start of the disc, in front of the places
    constexpr quint64 DISC_SIZE = 143432ULL * 2 * 0x8000;
    constexpr quint8 MIN_SECTOR_BITS = 9;
    constexpr quint8 MAX_SECTOR_BITS = 16;
    constexpr quint8 MAX_BLOCK_BITS = 28;
    constexpr int MAX_PARTS = 9;
    // The file is split where FAT32 has its limit: name.wbfs, name.wbf1, name.wbf2
    const QString path = file->GetPath();
    bool hasPart = path.endsWith(QStringLiteral(".wbfs"), Qt::CaseInsensitive) && file->GetPartCount() == 1;
    for(int number = 1; number <= MAX_PARTS && hasPart; number++)
    {
        const QString part = path.chopped(1) + QString::number(number);
        hasPart = QFileInfo::exists(part);
        if(hasPart)
        {
            file->AddPart(part);
        }
    }
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(USB_MAGIC.size() + sizeof(quint32)); // number of sectors
    const quint8 sectorBits = header.ReadU8();
    const quint8 blockBits = header.ReadU8();
    if(sectorBits < MIN_SECTOR_BITS || sectorBits > MAX_SECTOR_BITS || blockBits < MAX_SECTOR_BITS || blockBits > MAX_BLOCK_BITS)
    {
        ThrowDamaged();
    }
    const quint64 blockSize = 1ULL << blockBits;
    const quint64 count = DISC_SIZE >> blockBits;
    NByteParser list(file->ReadBlock((1ULL << sectorBits) + COPY_SIZE, count * sizeof(quint16)));
    std::vector<quint64> places;
    size_t used = 0;
    for(quint64 index = 0; index < count; index++)
    {
        places.push_back(list.ReadBe16() * blockSize);
        used = places.back() > 0 ? places.size() : used;
    }
    places.resize(used);
    const quint64 discSize = used * blockSize;
    const auto disc = std::make_shared<NFileReader>(file, discSize, [file, places = std::move(places), blockSize, discSize](quint64 offset, quint8* out, size_t wanted)
                                                    {
                                                        const quint64 inside = offset % blockSize;
                                                        const size_t count = offset < discSize ? static_cast<size_t>(std::min<quint64>(wanted, blockSize - inside)) : 0;
                                                        const quint64 place = count > 0 ? places[static_cast<size_t>(offset / blockSize)] : 0;
                                                        const size_t done = place > 0 ? file->ReadAt(place + inside, out, count) : 0;
                                                        std::fill(out + done, out + count, quint8{ 0 });
                                                        return count;
                                                    });
    return disc;
}

}

bool NDolphinImage::IsMatch(const NFileReader& file)
{
    const QByteArray magic = file.Peek(0, 4);
    return magic == WIA_MAGIC || magic == RVZ_MAGIC || magic == GCZ_MAGIC || magic == USB_MAGIC || IsSparse(file);
}

NDolphinImage::NDisc NDolphinImage::Open(const NFileReaderPtr& file)
{
    const QByteArray magic = file->Peek(0, 4);
    NDisc disc;
    if(magic == GCZ_MAGIC)
    {
        disc.data = OpenGcz(file);
    }
    else if(magic == USB_MAGIC)
    {
        disc.data = OpenUsb(file);
    }
    else if(magic == SPARSE_MAGIC)
    {
        disc.data = OpenSparse(file);
    }
    else
    {
        disc = NWiaImage::Open(file);
    }
    return disc;
}

}
