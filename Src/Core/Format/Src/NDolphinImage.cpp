#include "NDolphinImage.h"

#include <QCryptographicHash>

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

    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file)
    {
        const auto image = std::make_shared<NWiaImage>(file);
        image->ReadTables();
        NFileReaderPtr disc = NBlockImage::Open(file, image->discSize, image->chunkSize, [image](quint64 index)
                                                {
                                                    std::vector<quint8> block = image->LoadBlock(index);
                                                    return block;
                                                });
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

    struct NRegion
    {
        quint64 start = 0;
        quint64 end = 0;
        quint32 firstGroup = 0;
        quint32 groupCount = 0;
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
        if(discKind == WII)
        {
            ThrowUnsupported(QStringLiteral("Wii encryption"));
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
            // Chunks of several regions could only meet in one block of the disc if the regions do not start at a chunk.
            if(region.start % this->chunkSize != 0)
            {
                ThrowUnsupported(QStringLiteral("RVZ regions"));
            }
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

    // Pieces with their places, and a checksum at the end
    [[nodiscard]] QByteArray UnpackPurged(const NExtent& data, size_t size) const
    {
        constexpr quint64 HASH_SIZE = 20;
        if(data.size < HASH_SIZE)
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

    // Puts the padding back. position: on the disc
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

    [[nodiscard]] std::vector<quint8> LoadBlock(quint64 index) const
    {
        const quint64 start = index * this->chunkSize;
        std::vector<quint8> block(static_cast<size_t>(std::min(this->chunkSize, this->discSize - start)));
        const auto region = std::ranges::find_if(this->regions, [start](const NRegion& candidate)
                                                 {
                                                     return start >= candidate.start && start < candidate.end;
                                                 });
        if(region != this->regions.end())
        {
            const quint64 number = (start - region->start) / this->chunkSize;
            if(number >= region->groupCount || region->firstGroup + number >= this->groups.size())
            {
                ThrowDamaged();
            }
            const std::vector<quint8> data = LoadGroup(this->groups[static_cast<size_t>(region->firstGroup + number)], static_cast<size_t>(std::min(this->chunkSize, region->end - start)), start);
            std::ranges::copy(data, block.begin());
        }
        if(index == 0)
        {
            std::ranges::copy(this->firstBytes.first(static_cast<qsizetype>(std::min<quint64>(FIRST_DATA, block.size()))), block.begin());
        }
        return block;
    }

    [[nodiscard]] std::vector<quint8> LoadGroup(const NGroup& group, size_t size, quint64 position) const
    {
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
        if(group.isCompressed)
        {
            data = Unpack({ group.offset, group.size }, packedSize);
        }
        else
        {
            const QByteArray bytes = this->file->ReadBlock(group.offset, std::min<quint64>(group.size, packedSize));
            data.assign(bytes.begin(), bytes.end());
        }
        if(data.size() < packedSize)
        {
            ThrowDamaged();
        }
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

}

bool NDolphinImage::IsMatch(const NFileReader& file)
{
    const QByteArray magic = file.Peek(0, 4);
    return magic == WIA_MAGIC || magic == RVZ_MAGIC || magic == GCZ_MAGIC || IsSparse(file);
}

NFileReaderPtr NDolphinImage::Open(const NFileReaderPtr& file)
{
    const QByteArray magic = file->Peek(0, 4);
    NFileReaderPtr disc;
    if(magic == GCZ_MAGIC)
    {
        disc = OpenGcz(file);
    }
    else if(magic == SPARSE_MAGIC)
    {
        disc = OpenSparse(file);
    }
    else
    {
        disc = NWiaImage::Open(file);
    }
    return disc;
}

}
