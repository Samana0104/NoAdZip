#include "NWimResource.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockSource.h"
#include "NByteParser.h"
#include "NLzmsBlock.h"
#include "NLzxSource.h"
#include "NMemorySource.h"
#include "NXpressBlock.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_SIZE = 2 * 1024 * 1024; // the chunks are small, so one thread takes many of them

// chunkSize: of all chunks but the last one
void UnpackChunk(NWimMethod method, quint32 chunkSize, const QByteArray& packed, std::span<quint8> out)
{
    const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    if(bytes.size() == out.size())
    {
        std::ranges::copy(bytes, out.begin()); // chunks that do not get smaller are not packed
        return;
    }
    switch(method)
    {
    case NWimMethod::XPRESS:
        NXpressBlock::Unpack(bytes, out);
        break;
    case NWimMethod::LZX:
    {
        const unsigned windowBits = static_cast<unsigned>(std::bit_width(chunkSize - 1));
        NLzxSource source(MakeInput(std::make_unique<NMemorySource>(packed)), NLzxStyle{ windowBits, true }, out.size());
        source.ReadExact(out.data(), out.size());
        break;
    }
    case NWimMethod::LZMS:
        NLzmsBlock::Unpack(bytes, out);
        break;
    case NWimMethod::NONE:
        ThrowDamaged();
    }
}

}

NWimSource::NWimSource(NFileReaderPtr file, const NWimResource& resource, const NWimPacking& packing)
    : file(std::move(file))
    , resource(resource)
    , packing(packing)
{
    constexpr quint64 MAX_SMALL_SIZE = std::numeric_limits<quint32>::max();
    if((resource.flags & NWimResource::FLAG_PACKED) == 0)
    {
        this->packing.method = NWimMethod::NONE;
        return;
    }
    if(packing.method == NWimMethod::NONE || packing.chunkSize == 0)
    {
        ThrowDamaged();
    }
    this->chunkCount = (resource.size + packing.chunkSize - 1) / packing.chunkSize;
    this->offsetSize = resource.size > MAX_SMALL_SIZE ? sizeof(quint64) : sizeof(quint32);
    // The table leaves out the first chunk, which is always at 0.
    this->dataOffset = this->chunkCount > 0 ? (this->chunkCount - 1) * this->offsetSize : 0;
    if(this->dataOffset > resource.packedSize)
    {
        ThrowDamaged();
    }
}

NSourcePtr NWimSource::OpenParallel(const NFileReaderPtr& file, const NWimResource& resource, const NWimPacking& packing)
{
    const quint64 blockCount = (resource.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    NSourcePtr source;
    if(blockCount < 2 || (resource.flags & NWimResource::FLAG_PACKED) == 0)
    {
        source = std::make_unique<NWimSource>(file, resource, packing);
    }
    else
    {
        source = std::make_unique<NBlockSource>(blockCount, BLOCK_SIZE, [file, resource, packing](quint64 index)
                                                {
                                                    const quint64 offset = index * BLOCK_SIZE;
                                                    NBlockSource::NBlock data(static_cast<size_t>(std::min(BLOCK_SIZE, resource.size - offset)));
                                                    NWimSource part(file, resource, packing);
                                                    part.Skip(offset);
                                                    part.ReadExact(data.data(), data.size());
                                                    return data;
                                                });
    }
    return source;
}

quint64 NWimSource::GetChunkOffset(quint64 index) const
{
    quint64 offset = 0;
    if(index == this->chunkCount)
    {
        offset = this->resource.packedSize - this->dataOffset;
    }
    else if(index > 0)
    {
        const QByteArray entry = this->file->ReadBlock(this->resource.offset + (index - 1) * this->offsetSize, this->offsetSize);
        offset = this->offsetSize == sizeof(quint32) ? qFromLittleEndian<quint32>(entry.constData()) : qFromLittleEndian<quint64>(entry.constData());
    }
    return offset;
}

void NWimSource::ReadChunk()
{
    const quint64 index = this->position / this->packing.chunkSize;
    if(this->chunkIndex == index)
    {
        return;
    }
    const quint64 start = GetChunkOffset(index);
    const quint64 end = GetChunkOffset(index + 1);
    const quint64 size = std::min<quint64>(this->packing.chunkSize, this->resource.size - index * this->packing.chunkSize);
    if(end < start || end - start > size || end > this->resource.packedSize - this->dataOffset)
    {
        ThrowDamaged();
    }
    const QByteArray packed = this->file->ReadBlock(this->resource.offset + this->dataOffset + start, end - start);
    this->chunkIndex = index;
    this->chunk.resize(static_cast<size_t>(size));
    UnpackChunk(this->packing.method, this->packing.chunkSize, packed, this->chunk);
}

size_t NWimSource::Read(quint8* out, size_t size)
{
    size_t count = static_cast<size_t>(std::min<quint64>(size, this->resource.size - this->position));
    if(count == 0)
    {
        return 0;
    }
    if(this->packing.method == NWimMethod::NONE)
    {
        count = this->file->ReadAt(this->resource.offset + this->position, out, count);
    }
    else
    {
        ReadChunk();
        const size_t start = static_cast<size_t>(this->position % this->packing.chunkSize);
        count = std::min(count, this->chunk.size() - start);
        std::memcpy(out, this->chunk.data() + start, count);
    }
    this->position += count;
    return count;
}

void NWimSource::Skip(quint64 size)
{
    if(size > this->resource.size - this->position)
    {
        ThrowDamaged();
    }
    this->position += size;
}

void NWimSolid::AddResource(const NFileReader& file, const NWimResource& resource)
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint32 MAX_METHOD = 3;
    NByteParser header(file.ReadBlock(resource.offset, HEADER_SIZE));
    const quint64 size = header.ReadLe64();
    const quint32 chunkSize = header.ReadLe32();
    const quint32 methodId = header.ReadLe32();
    if(chunkSize == 0 || chunkSize > NLzmsBlock::MAX_SIZE || methodId > MAX_METHOD)
    {
        ThrowDamaged();
    }
    // A table with the packed sizes of the chunks comes next, then the chunks.
    const quint64 chunkCount = size / chunkSize + (size % chunkSize != 0 ? 1 : 0);
    if(chunkCount > resource.packedSize / sizeof(quint32))
    {
        ThrowDamaged();
    }
    NByteParser table(file.ReadBlock(resource.offset + HEADER_SIZE, chunkCount * sizeof(quint32)));
    quint64 offset = resource.offset + HEADER_SIZE + chunkCount * sizeof(quint32);
    quint64 left = size;
    for(quint64 index = 0; index < chunkCount; index++)
    {
        NChunk chunk;
        chunk.offset = offset;
        chunk.packedSize = table.ReadLe32();
        chunk.size = static_cast<quint32>(std::min<quint64>(left, chunkSize));
        chunk.normalSize = chunkSize;
        chunk.method = static_cast<NWimMethod>(methodId);
        if(chunk.packedSize > chunk.size)
        {
            ThrowDamaged();
        }
        offset += chunk.packedSize;
        left -= chunk.size;
        this->chunks.push_back(chunk);
    }
    this->maxChunkSize = std::max(this->maxChunkSize, chunkSize);
}

std::vector<quint8> NWimSolid::ReadChunk(const NFileReader& file, size_t index) const
{
    const NChunk& chunk = this->chunks[index];
    const QByteArray packed = file.ReadBlock(chunk.offset, chunk.packedSize);
    std::vector<quint8> data(chunk.size);
    UnpackChunk(chunk.method, chunk.normalSize, packed, data);
    return data;
}

NSourcePtr NWimSolid::Open(const NFileReaderPtr& file, const std::shared_ptr<const NWimSolid>& solid)
{
    return std::make_unique<NBlockSource>(solid->chunks.size(), solid->maxChunkSize, [file, solid](quint64 index)
                                          {
                                              NBlockSource::NBlock data = solid->ReadChunk(*file, index);
                                              return data;
                                          });
}

}
