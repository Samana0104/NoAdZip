#include "NDmgImage.h"

#include <QXmlStreamReader>

#include "NAdcBlock.h"
#include "NArchiveError.h"
#include "NByteParser.h"
#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NLzfseBlock.h"
#include "NXzDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 TRAILER_SIZE = 512;
constexpr quint32 METHOD_ZERO = 0;
constexpr quint32 METHOD_STORED = 1;
constexpr quint32 METHOD_UNUSED = 2;
constexpr quint32 METHOD_ADC = 0x80000004;
constexpr quint32 METHOD_ZLIB = 0x80000005;
constexpr quint32 METHOD_BZIP2 = 0x80000006;
constexpr quint32 METHOD_LZFSE = 0x80000007;
constexpr quint32 METHOD_XZ = 0x80000008;
constexpr quint32 METHOD_COMMENT = 0x7FFFFFFE;
constexpr quint32 METHOD_END = 0xFFFFFFFF;

// The tables are in a property list: a dictionary "resource-fork" with an array "blkx", whose items have a key "Data".
std::vector<QByteArray> ReadTables(const QByteArray& list)
{
    std::vector<QByteArray> tables;
    QXmlStreamReader xml(list);
    QString key;
    bool isInTables = false;
    while(!xml.atEnd())
    {
        xml.readNext();
        if(xml.isEndElement() && xml.name() == QLatin1StringView("array"))
        {
            isInTables = false;
        }
        if(!xml.isStartElement())
        {
            continue;
        }
        if(xml.name() == QLatin1StringView("key"))
        {
            key = xml.readElementText();
        }
        else if(xml.name() == QLatin1StringView("array"))
        {
            isInTables = key == QLatin1StringView("blkx");
        }
        else if(xml.name() == QLatin1StringView("data") && isInTables && key == QLatin1StringView("Data"))
        {
            tables.push_back(QByteArray::fromBase64(xml.readElementText().toLatin1()));
        }
    }
    return tables;
}

}

bool NDmgImage::IsMatch(const NFileReader& file)
{
    const quint64 size = file.GetSize();
    const bool isMatch = size > TRAILER_SIZE && file.Peek(size - TRAILER_SIZE, 4) == "koly";
    return isMatch;
}

NDmgImage::NDmgImage(NFileReaderPtr file)
    : file(std::move(file))
{
    constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
    NByteParser trailer(this->file->ReadBlock(this->file->GetSize() - TRAILER_SIZE, TRAILER_SIZE));
    trailer.Seek(24);
    const quint64 dataOffset = trailer.ReadBe64();
    trailer.Seek(60);
    const quint32 segmentCount = trailer.ReadBe32();
    trailer.Seek(216);
    const quint64 listOffset = trailer.ReadBe64();
    const quint64 listSize = trailer.ReadBe64();
    if(segmentCount > 1 || listSize == 0)
    {
        ThrowUnsupported(segmentCount > 1 ? QStringLiteral("DMG segments") : QStringLiteral("DMG resource fork"));
    }
    if(listSize > MAX_LIST_SIZE)
    {
        ThrowDamaged();
    }
    for(const QByteArray& table : ReadTables(this->file->ReadBlock(listOffset, listSize)))
    {
        ReadTable(table, dataOffset);
    }
    std::ranges::sort(this->chunks, {}, &NChunk::start);
    std::ranges::sort(this->partitions, {}, &NPartition::offset);
    quint64 end = 0;
    for(const NChunk& chunk : this->chunks)
    {
        if(chunk.start < end)
        {
            ThrowDamaged();
        }
        end = chunk.start + chunk.size;
    }
    if(this->partitions.empty())
    {
        ThrowDamaged();
    }
}

void NDmgImage::ReadTable(const QByteArray& table, quint64 dataOffset)
{
    constexpr quint64 COUNT_POS = 200;
    constexpr quint64 MAX_SECTORS = 1ULL << 48;
    NByteParser parser(table);
    if(parser.ReadBytes(4) != "mish")
    {
        ThrowDamaged();
    }
    parser.Skip(sizeof(quint32));
    const quint64 firstSector = parser.ReadBe64();
    const quint64 sectorCount = parser.ReadBe64();
    const quint64 tableOffset = parser.ReadBe64();
    if(firstSector > MAX_SECTORS || sectorCount > MAX_SECTORS)
    {
        ThrowDamaged();
    }
    this->partitions.push_back({ firstSector * SECTOR, sectorCount * SECTOR });
    this->diskSize = std::max(this->diskSize, (firstSector + sectorCount) * SECTOR);
    parser.Seek(COUNT_POS);
    const quint32 count = parser.ReadBe32();
    for(quint32 index = 0; index < count; index++)
    {
        NChunk chunk;
        chunk.method = parser.ReadBe32();
        parser.Skip(sizeof(quint32));
        const quint64 start = parser.ReadBe64();
        const quint64 size = parser.ReadBe64();
        chunk.offset = dataOffset + tableOffset + parser.ReadBe64();
        chunk.packedSize = parser.ReadBe64();
        if(chunk.method == METHOD_END)
        {
            break;
        }
        if(start > sectorCount || size > sectorCount - start)
        {
            ThrowDamaged();
        }
        chunk.start = (firstSector + start) * SECTOR;
        chunk.size = size * SECTOR;
        const bool hasData = chunk.method != METHOD_ZERO && chunk.method != METHOD_UNUSED && chunk.method != METHOD_COMMENT;
        if(hasData && chunk.size > 0)
        {
            this->chunks.push_back(chunk);
        }
    }
}

const std::vector<NDmgImage::NPartition>& NDmgImage::GetPartitions() const
{
    return this->partitions;
}

NFileReaderPtr NDmgImage::OpenDisk(const std::shared_ptr<NDmgImage>& image)
{
    NFileReaderPtr disk = std::make_shared<NFileReader>(image->file, image->diskSize, [image](quint64 offset, quint8* out, size_t size)
                                                        {
                                                            const size_t count = image->ReadAt(offset, out, size);
                                                            return count;
                                                        });
    return disk;
}

size_t NDmgImage::ReadAt(quint64 offset, quint8* out, size_t size)
{
    const size_t total = static_cast<size_t>(std::min<quint64>(size, this->diskSize - std::min(offset, this->diskSize)));
    size_t done = 0;
    while(done < total)
    {
        const quint64 position = offset + done;
        const auto next = std::ranges::upper_bound(this->chunks, position, {}, &NChunk::start);
        const quint64 nextStart = next == this->chunks.end() ? this->diskSize : next->start;
        const size_t index = static_cast<size_t>(next - this->chunks.begin()) - 1;
        const NChunk* chunk = next == this->chunks.begin() ? nullptr : &this->chunks[index];
        const quint64 inside = chunk ? position - chunk->start : 0;
        size_t count = 0;
        if(!chunk || inside >= chunk->size)
        {
            count = static_cast<size_t>(std::min<quint64>(total - done, nextStart - position));
            std::memset(out + done, 0, count);
        }
        else
        {
            count = static_cast<size_t>(std::min<quint64>(total - done, chunk->size - inside));
            if(chunk->method == METHOD_STORED)
            {
                if(inside + count > chunk->packedSize || this->file->ReadAt(chunk->offset + inside, out + done, count) != count)
                {
                    ThrowDamaged();
                }
            }
            else
            {
                std::memcpy(out + done, GetBlock(index)->data() + inside, count);
            }
        }
        done += count;
    }
    return total;
}

NDmgImage::NBlockPtr NDmgImage::GetBlock(size_t index)
{
    constexpr quint64 MAX_KEPT_SIZE = 128ULL * 1024 * 1024;
    {
        const std::scoped_lock lock(this->keptMutex);
        const auto found = std::ranges::find(this->kept, index, &NKept::chunk);
        if(found != this->kept.end())
        {
            const NKept item = *found;
            this->kept.erase(found);
            this->kept.push_front(item);
            return item.block;
        }
    }
    // Two threads can unpack the same chunk at once. That is rare, and does no harm.
    const NBlockPtr block = Unpack(this->chunks[index]);
    {
        const std::scoped_lock lock(this->keptMutex);
        this->kept.push_front({ index, block });
        this->keptSize += block->size();
        while(this->keptSize > MAX_KEPT_SIZE && this->kept.size() > 1)
        {
            this->keptSize -= this->kept.back().block->size();
            this->kept.pop_back();
        }
    }
    return block;
}

NDmgImage::NBlockPtr NDmgImage::Unpack(const NChunk& chunk) const
{
    constexpr quint64 MAX_CHUNK_SIZE = 64ULL * 1024 * 1024;
    constexpr quint64 ZLIB_HEADER_SIZE = 2;
    if(chunk.size > MAX_CHUNK_SIZE || chunk.packedSize > 2 * MAX_CHUNK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const auto block = std::make_shared<std::vector<quint8>>(static_cast<size_t>(chunk.size));
    if(chunk.method == METHOD_ADC || chunk.method == METHOD_LZFSE)
    {
        const QByteArray packed = this->file->ReadBlock(chunk.offset, chunk.packedSize);
        const std::span<const quint8> data(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
        if(chunk.method == METHOD_ADC)
        {
            NAdcBlock::Unpack(data, *block);
        }
        else
        {
            NLzfseBlock::Unpack(data, *block);
        }
        return block;
    }
    const NInputPtr input = MakeInput(std::make_unique<NFileSource>(this->file, chunk.offset, chunk.packedSize));
    NSourcePtr source;
    switch(chunk.method)
    {
    case METHOD_ZLIB:
        input->Skip(ZLIB_HEADER_SIZE);
        source = std::make_unique<NInflateDecoder>(input);
        break;
    case METHOD_BZIP2:
        source = std::make_unique<NBzip2Decoder>(input);
        break;
    case METHOD_XZ:
        source = std::make_unique<NXzDecoder>(input);
        break;
    default:
        ThrowUnsupported(QStringLiteral("DMG"));
    }
    source->ReadExact(block->data(), block->size());
    return block;
}

}
