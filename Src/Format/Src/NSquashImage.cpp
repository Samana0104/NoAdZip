#include "NSquashImage.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NInflateDecoder.h"
#include "NLz4Decoder.h"
#include "NLzoBlock.h"
#include "NMemorySource.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 96;
constexpr size_t METADATA_SIZE = 8192;
constexpr quint32 MAX_BLOCK_SIZE = 1024 * 1024;
constexpr quint64 MAX_CACHE_MEMORY = 64ULL * 1024 * 1024;
constexpr quint32 SIZE_MASK = 0x00FFFFFF;
constexpr quint32 STORED_FLAG = 0x01000000;

// Returns the size of a Linux program, without data that was added behind it.
quint64 GetElfSize(const QByteArray& head)
{
    constexpr char CLASS_64 = 2;
    constexpr qsizetype CLASS_OFFSET = 4;
    NByteParser parser(head);
    quint64 sectionOffset = 0;
    if(head.at(CLASS_OFFSET) == CLASS_64)
    {
        constexpr quint64 SECTION_OFFSET = 40;
        parser.Seek(SECTION_OFFSET);
        sectionOffset = parser.ReadLe64();
    }
    else
    {
        constexpr quint64 SECTION_OFFSET = 32;
        parser.Seek(SECTION_OFFSET);
        sectionOffset = parser.ReadLe32();
    }
    constexpr quint64 FIELDS_BETWEEN = 4 + 2 * 3; // flags, and the sizes of the headers
    parser.Skip(FIELDS_BETWEEN);
    const quint64 sectionSize = parser.ReadLe16();
    const quint64 sectionCount = parser.ReadLe16();
    return sectionOffset + sectionSize * sectionCount;
}

}

NSquashImage::NSquashImage(NFileReaderPtr file, quint64 start)
    : file(std::move(file))
    , start(start)
{
    constexpr quint16 VERSION = 4;
    NByteParser parser(this->file->ReadBlock(start, HEADER_SIZE));
    parser.Skip(3 * sizeof(quint32)); // magic, number of inodes, time
    this->blockSize = parser.ReadLe32();
    this->fragmentCount = parser.ReadLe32();
    const quint16 methodId = parser.ReadLe16();
    parser.Skip(3 * sizeof(quint16)); // block size again, flags, number of owners
    const quint16 version = parser.ReadLe16();
    parser.Skip(sizeof(quint16));
    this->rootInode = parser.ReadLe64();
    this->endOffset = parser.ReadLe64();
    parser.Skip(2 * sizeof(quint64)); // owners and attributes
    this->inodeTable = parser.ReadLe64();
    this->directoryTable = parser.ReadLe64();
    this->fragmentTable = parser.ReadLe64();
    if(version != VERSION)
    {
        ThrowUnsupported(QStringLiteral("SquashFS %1").arg(version));
    }
    if(methodId < static_cast<quint16>(NMethod::ZLIB) || methodId > static_cast<quint16>(NMethod::ZSTD))
    {
        ThrowUnsupported(QStringLiteral("SquashFS method %1").arg(methodId));
    }
    this->method = static_cast<NMethod>(methodId);
    if(!std::has_single_bit(this->blockSize) || this->blockSize > MAX_BLOCK_SIZE)
    {
        ThrowDamaged();
    }
}

std::optional<quint64> NSquashImage::Find(const NFileReader& file)
{
    constexpr size_t ELF_HEADER_SIZE = 64;
    constexpr qsizetype APP_IMAGE_OFFSET = 8;
    const QByteArray head = file.Peek(0, ELF_HEADER_SIZE);
    if(head.size() < static_cast<qsizetype>(ELF_HEADER_SIZE))
    {
        return std::nullopt;
    }
    std::optional<quint64> start = 0;
    if(head.startsWith("\x7F"
                       "ELF") &&
       head.sliced(APP_IMAGE_OFFSET).startsWith("AI\x02"))
    {
        start = GetElfSize(head);
    }
    const QByteArray magic = file.Peek(*start, sizeof(MAGIC));
    if(magic.size() < static_cast<qsizetype>(sizeof(MAGIC)) || qFromLittleEndian<quint32>(magic.constData()) != MAGIC)
    {
        start.reset();
    }
    return start;
}

quint32 NSquashImage::GetBlockSize() const
{
    return this->blockSize;
}

quint64 NSquashImage::GetInodeTable() const
{
    return this->inodeTable;
}

quint64 NSquashImage::GetDirectoryTable() const
{
    return this->directoryTable;
}

quint64 NSquashImage::GetRootInode() const
{
    return this->rootInode;
}

NSquashImage::NBlock NSquashImage::Unpack(const QByteArray& packed, size_t maxSize) const
{
    constexpr qsizetype ZLIB_HEADER_SIZE = 2;
    const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    NBlock data;
    NSourcePtr source;
    switch(this->method)
    {
    case NMethod::ZLIB:
        source = std::make_unique<NInflateDecoder>(MakeInput(std::make_unique<NMemorySource>(packed.sliced(std::min(ZLIB_HEADER_SIZE, packed.size())))));
        break;
    case NMethod::LZMA:
        source = NStreamPacker::Open(NPackerKind::LZMA, std::make_unique<NMemorySource>(packed));
        break;
    case NMethod::XZ:
        source = NStreamPacker::Open(NPackerKind::XZ, std::make_unique<NMemorySource>(packed));
        break;
    case NMethod::ZSTD:
        source = NStreamPacker::Open(NPackerKind::ZSTD, std::make_unique<NMemorySource>(packed));
        break;
    case NMethod::LZO:
        data.resize(maxSize);
        data.resize(NLzoBlock::Unpack(bytes, data));
        break;
    case NMethod::LZ4:
        data = NLz4Decoder::UnpackBlock(bytes, maxSize);
        break;
    }
    if(source)
    {
        data.resize(maxSize);
        data.resize(source->ReadFully(data.data(), maxSize));
    }
    return data;
}

std::pair<NSquashImage::NBlock, quint64> NSquashImage::ReadMetadata(quint64 offset) const
{
    constexpr quint16 METADATA_STORED = 0x8000;
    const quint16 header = qFromLittleEndian<quint16>(this->file->ReadBlock(this->start + offset, sizeof(quint16)).constData());
    const quint16 size = header & (METADATA_STORED - 1);
    if(size == 0 || size > METADATA_SIZE)
    {
        ThrowDamaged();
    }
    const quint64 dataOffset = offset + sizeof(quint16);
    const QByteArray packed = this->file->ReadBlock(this->start + dataOffset, size);
    NBlock data;
    if((header & METADATA_STORED) != 0)
    {
        data.assign(packed.begin(), packed.end());
    }
    else
    {
        data = Unpack(packed, METADATA_SIZE);
    }
    return { std::move(data), dataOffset + size };
}

void NSquashImage::ReadFragmentTable()
{
    constexpr quint64 ENTRY_SIZE = 16;
    constexpr quint64 ENTRIES_PER_BLOCK = METADATA_SIZE / ENTRY_SIZE;
    if(this->fragmentCount == 0)
    {
        return;
    }
    const quint64 blockCount = (this->fragmentCount + ENTRIES_PER_BLOCK - 1) / ENTRIES_PER_BLOCK;
    NByteParser offsets(this->file->ReadBlock(this->start + this->fragmentTable, blockCount * sizeof(quint64)));
    for(quint64 index = 0; index < blockCount; index++)
    {
        const NBlock data = ReadMetadata(offsets.ReadLe64()).first;
        const quint64 count = std::min<quint64>(ENTRIES_PER_BLOCK, this->fragmentCount - this->fragments.size());
        NByteParser parser(QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size())));
        for(quint64 entry = 0; entry < count; entry++)
        {
            NFragmentPlace place;
            place.offset = parser.ReadLe64();
            place.sizeField = parser.ReadLe32();
            parser.Skip(sizeof(quint32));
            this->fragments.push_back(place);
        }
    }
}

NSquashImage::NBlock NSquashImage::ReadData(quint64 offset, quint32 sizeField, size_t maxSize) const
{
    const quint32 size = sizeField & SIZE_MASK;
    if(size > this->blockSize)
    {
        ThrowDamaged();
    }
    const QByteArray packed = this->file->ReadBlock(this->start + offset, size);
    NBlock data;
    if((sizeField & STORED_FLAG) != 0)
    {
        data.assign(packed.begin(), packed.end());
    }
    else
    {
        data = Unpack(packed, maxSize);
    }
    return data;
}

NSquashImage::NFragmentPtr NSquashImage::GetFragment(quint32 index) const
{
    const std::scoped_lock lock(this->cacheMutex);
    auto found = std::ranges::find(this->cache, index, &std::pair<quint32, NFragmentPtr>::first);
    if(found == this->cache.end())
    {
        if(this->cache.size() >= MAX_CACHE_MEMORY / this->blockSize)
        {
            this->cache.pop_front();
        }
        found = this->cache.insert(this->cache.end(), { index, std::make_shared<NFragment>() });
    }
    NFragmentPtr fragment = found->second;
    return fragment;
}

NSquashImage::NBlock NSquashImage::ReadTail(const NSquashTail& tail) const
{
    if(tail.fragment >= this->fragments.size())
    {
        ThrowDamaged();
    }
    const NFragmentPtr fragment = GetFragment(tail.fragment);
    const std::scoped_lock lock(fragment->mutex); // only one thread unpacks a fragment, the others wait for it
    if(!fragment->data)
    {
        const NFragmentPlace& place = this->fragments[tail.fragment];
        fragment->data = ReadData(place.offset, place.sizeField, this->blockSize);
    }
    const NBlock& data = *fragment->data;
    if(tail.offset > data.size() || tail.size > data.size() - tail.offset)
    {
        ThrowDamaged();
    }
    const auto first = data.begin() + tail.offset;
    return NBlock(first, first + static_cast<ptrdiff_t>(tail.size));
}

NSourcePtr NSquashImage::OpenFile(const std::shared_ptr<const NSquashImage>& image, NSquashFile file)
{
    const quint64 count = file.blocks.size() + (file.tail ? 1 : 0);
    NSourcePtr source = std::make_unique<NBlockSource>(count, image->blockSize, [image, file = std::move(file)](quint64 index)
                                                       {
                                                           NBlock data;
                                                           if(index >= file.blocks.size())
                                                           {
                                                               data = image->ReadTail(*file.tail);
                                                               return data;
                                                           }
                                                           const NSquashFile::NPart& part = file.blocks[index];
                                                           if(part.sizeField == 0)
                                                           {
                                                               data.resize(part.size);
                                                           }
                                                           else
                                                           {
                                                               data = image->ReadData(part.offset, part.sizeField, part.size);
                                                           }
                                                           if(data.size() != part.size)
                                                           {
                                                               ThrowDamaged();
                                                           }
                                                           return data;
                                                       });
    return source;
}

}
