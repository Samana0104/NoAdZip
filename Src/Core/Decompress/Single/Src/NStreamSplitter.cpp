#include "NStreamSplitter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NBzip2Splitter.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NLzma2Decoder.h"
#include "NPartSource.h"
#include "NPbzDecoder.h"
#include "NSpareThreads.h"
#include "NXzDecoder.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_BLOCK_SIZE = 256ULL * 1024 * 1024; // larger blocks are unpacked without keeping them in memory

struct NBlockRange
{
    NPackedRange packed;
    quint64 size = 0; // of the unpacked data
    QByteArray flags; // of the xz stream
};
// Empty if the stream cannot be split.
using NBlockRanges = std::vector<NBlockRange>;

// Reads small headers that are spread over a large range.
class NHeaderReader final
{
public:
    NHeaderReader(const NFileReader& file, const NPackedRange& range)
        : file(file)
        , range(range)
    {
    }

    // Throws DAMAGED behind the end of the range.
    [[nodiscard]] NByteParser Read(quint64 offset, quint64 size)
    {
        constexpr quint64 BUFFER_SIZE = 512;
        if(offset > this->range.size || size > this->range.size - offset)
        {
            ThrowDamaged();
        }
        if(offset < this->bufferOffset || offset + size > this->bufferOffset + static_cast<quint64>(this->buffer.size()))
        {
            this->buffer = this->file.Peek(this->range.offset + offset, static_cast<size_t>(std::max(size, BUFFER_SIZE)));
            this->bufferOffset = offset;
            if(static_cast<quint64>(this->buffer.size()) < size)
            {
                ThrowDamaged(); // the range goes past the end of the file
            }
        }
        return NByteParser(this->buffer.sliced(static_cast<qsizetype>(offset - this->bufferOffset), static_cast<qsizetype>(size)));
    }

private:
    const NFileReader& file;
    NPackedRange range;
    QByteArray buffer;
    quint64 bufferOffset = 0;
};

// The blocks of a zstd file are whole frames. Tools such as pzstd write many of them.
NBlockRanges FindZstdFrames(const NFileReader& file, const NPackedRange& range)
{
    constexpr quint64 MAX_HEADER_SIZE = 18;
    constexpr quint64 BLOCK_HEADER_SIZE = 3;
    constexpr quint64 MAX_FRAME_BLOCK = 128 * 1024;
    constexpr quint32 REPEAT = 1;
    constexpr quint8 SINGLE_SEGMENT = 0x20;
    constexpr quint8 HAS_CHECKSUM = 0x04;
    constexpr std::array<quint64, 4> DICTIONARY_SIZES{ 0, 1, 2, 4 };
    constexpr std::array<quint64, 4> CONTENT_SIZES{ 0, 2, 4, 8 };

    NBlockRanges frames;
    NHeaderReader reader(file, range);
    quint64 offset = 0;
    while(offset < range.size)
    {
        NByteParser header = reader.Read(offset, std::min(MAX_HEADER_SIZE, range.size - offset));
        if(header.ReadLe32() != NZstdDecoder::MAGIC)
        {
            return {}; // skippable frames or other data
        }
        const quint8 descriptor = header.ReadU8();
        const bool isSingleSegment = (descriptor & SINGLE_SEGMENT) != 0;
        const quint64 contentSize = isSingleSegment ? std::max<quint64>(CONTENT_SIZES[descriptor >> 6], 1) : CONTENT_SIZES[descriptor >> 6];
        quint64 end = offset + header.GetPos() + (isSingleSegment ? 0 : 1) + DICTIONARY_SIZES[descriptor & 3] + contentSize;
        quint64 blockCount = 0;
        bool isLast = false;
        while(!isLast)
        {
            NByteParser block = reader.Read(end, BLOCK_HEADER_SIZE);
            const quint32 value = block.ReadLe16() | (static_cast<quint32>(block.ReadU8()) << 16);
            isLast = (value & 1) != 0;
            end += BLOCK_HEADER_SIZE + (((value >> 1) & 3) == REPEAT ? 1 : value >> 3);
            blockCount++;
        }
        end += (descriptor & HAS_CHECKSUM) != 0 ? sizeof(quint32) : 0;
        frames.push_back({ { offset, end - offset }, blockCount * MAX_FRAME_BLOCK, {} });
        offset = end;
    }
    return frames;
}

// The blocks of an lzip file are its members. Each one ends with its size.
NBlockRanges FindLzipMembers(const NFileReader& file, const NPackedRange& range)
{
    constexpr quint64 HEADER_SIZE = 6;
    constexpr quint64 TRAILER_SIZE = 20;
    NBlockRanges members;
    quint64 end = range.size;
    while(end > 0)
    {
        if(end < HEADER_SIZE + TRAILER_SIZE)
        {
            return {};
        }
        NByteParser trailer(file.ReadBlock(range.offset + end - TRAILER_SIZE, TRAILER_SIZE));
        trailer.Skip(sizeof(quint32)); // checksum
        const quint64 size = trailer.ReadLe64();
        const quint64 packedSize = trailer.ReadLe64();
        if(packedSize < HEADER_SIZE + TRAILER_SIZE || packedSize > end || file.Peek(range.offset + end - packedSize, sizeof(quint32)) != QByteArrayView("LZIP"))
        {
            return {};
        }
        end -= packedSize;
        members.push_back({ { end, packedSize }, size, {} });
    }
    std::ranges::reverse(members);
    return members;
}

// Every stream in an xz file ends with a list of its blocks.
NBlockRanges FindXzBlocks(const NFileReader& file, const NPackedRange& range)
{
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 FOOTER_SIZE = 12;
    constexpr quint64 ALIGNMENT = 4;
    constexpr quint64 MAX_INDEX_SIZE = 64 * 1024 * 1024;
    constexpr quint64 FLAGS_OFFSET = 6; // in the header
    NBlockRanges blocks;
    quint64 end = range.size;
    while(end > 0)
    {
        if(end < HEADER_SIZE + FOOTER_SIZE)
        {
            return {};
        }
        NByteParser footer(file.ReadBlock(range.offset + end - FOOTER_SIZE, FOOTER_SIZE));
        footer.Skip(sizeof(quint32)); // checksum
        const quint64 indexSize = (footer.ReadLe32() + quint64{ 1 }) * ALIGNMENT;
        const QByteArray flags = footer.ReadBytes(2);
        if(footer.ReadBytes(2) != QByteArrayView("YZ") || indexSize > MAX_INDEX_SIZE || indexSize > end - HEADER_SIZE - FOOTER_SIZE)
        {
            return {};
        }
        const quint64 indexOffset = end - FOOTER_SIZE - indexSize;
        const QByteArray index = file.ReadBlock(range.offset + indexOffset, indexSize);
        const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(index.constData()), static_cast<size_t>(index.size()) - sizeof(quint32));
        if(crc != qFromLittleEndian<quint32>(index.constData() + index.size() - sizeof(quint32)))
        {
            return {};
        }

        NByteParser parser(index);
        parser.Skip(1);
        const quint64 count = NXzDecoder::ReadNumber(parser);
        if(count > indexSize)
        {
            return {};
        }
        NBlockRanges streamBlocks;
        quint64 offset = 0;
        for(quint64 block = 0; block < count; block++)
        {
            const quint64 packedSize = NXzDecoder::ReadNumber(parser);
            const quint64 size = NXzDecoder::ReadNumber(parser);
            if(packedSize == 0 || packedSize > indexOffset - offset)
            {
                return {};
            }
            streamBlocks.push_back({ { offset, packedSize }, size, flags });
            offset += (packedSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
            if(offset > indexOffset)
            {
                return {};
            }
        }
        if(offset + HEADER_SIZE > indexOffset)
        {
            return {};
        }
        const quint64 start = indexOffset - offset;
        end = start - HEADER_SIZE;
        const QByteArray header = file.ReadBlock(range.offset + end, HEADER_SIZE);
        if(!header.startsWith(NXzDecoder::GetMagic()) || header.sliced(FLAGS_OFFSET, flags.size()) != flags)
        {
            return {};
        }
        for(NBlockRange& block : streamBlocks | std::views::reverse)
        {
            block.packed.offset += start;
            blocks.push_back(block);
        }
    }
    std::ranges::reverse(blocks);
    return blocks;
}

// A block of LZMA2 goes from one reset of the dictionary to the next.
NBlockRanges FindLzma2Blocks(const NFileReader& file, const NPackedRange& range)
{
    constexpr quint64 COPY_HEADER_SIZE = 3;
    constexpr quint64 PACKED_HEADER_SIZE = 5;
    constexpr quint8 COPY_WITH_RESET = 0x01;
    constexpr quint8 PACKED = 0x80;
    constexpr quint8 PACKED_WITH_PROPS = 0xC0;
    constexpr quint8 PACKED_WITH_RESET = 0xE0;
    constexpr quint8 SIZE_MASK = 0x1F;
    NBlockRanges blocks;
    NHeaderReader reader(file, range);
    quint64 offset = 0;
    while(true)
    {
        const quint8 control = reader.Read(offset, 1).ReadU8();
        if(control == 0)
        {
            break;
        }
        if(control == COPY_WITH_RESET || control >= PACKED_WITH_RESET)
        {
            blocks.push_back({ { offset, 0 }, 0, {} });
        }
        if(blocks.empty())
        {
            return {};
        }
        quint64 chunkSize = 0;
        quint64 size = 0;
        if(control >= PACKED)
        {
            NByteParser header = reader.Read(offset + 1, PACKED_HEADER_SIZE - 1);
            size = (static_cast<quint64>(control & SIZE_MASK) << 16) + header.ReadBe16() + 1;
            chunkSize = PACKED_HEADER_SIZE + (control >= PACKED_WITH_PROPS ? 1 : 0) + header.ReadBe16() + 1;
        }
        else
        {
            size = reader.Read(offset + 1, COPY_HEADER_SIZE - 1).ReadBe16() + quint64{ 1 };
            chunkSize = COPY_HEADER_SIZE + size;
        }
        offset += chunkSize;
        blocks.back().packed.size += chunkSize;
        blocks.back().size += size;
    }
    return blocks;
}

// Runs a finder. Errors mean that the stream has to be read from its start, which finds the damaged place.
template <typename TFinder>
NBlockRanges Find(const TFinder& finder, const NFileReader& file, const NPackedRange& range)
{
    NBlockRanges blocks;
    try
    {
        blocks = finder(file, range);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        blocks.clear();
    }
    const bool isTooLarge = std::ranges::any_of(blocks, [](const NBlockRange& block)
                                                {
                                                    return block.size > MAX_BLOCK_SIZE;
                                                });
    if(isTooLarge || blocks.size() < 2)
    {
        blocks.clear();
    }
    return blocks;
}

// The chunks around the data of Apple. The flags are the letter of the method.
NBlockRanges FindPbzChunks(const NFileReader& file, const NPackedRange& range)
{
    constexpr quint64 LETTER_PLACE = 3;
    NHeaderReader reader(file, range);
    const QByteArray letter = reader.Read(LETTER_PLACE, 1).ReadBytes(1);
    NBlockRanges blocks;
    quint64 pos = NPbzDecoder::HEADER_SIZE;
    while(pos < range.size)
    {
        NByteParser header = reader.Read(pos, NPbzDecoder::CHUNK_HEADER_SIZE);
        NBlockRange block;
        block.size = header.ReadBe64();
        block.packed.size = header.ReadBe64();
        block.packed.offset = pos + NPbzDecoder::CHUNK_HEADER_SIZE;
        block.flags = letter;
        if(block.packed.size > range.size - block.packed.offset)
        {
            ThrowDamaged();
        }
        pos = block.packed.offset + block.packed.size;
        blocks.push_back(std::move(block));
    }
    return blocks;
}

// Throws DAMAGED if a block does not have the size that the file says.
class NSizeCheck final : public NByteSource
{
public:
    NSizeCheck(NSourcePtr source, quint64 size)
        : source(std::move(source))
        , leftSize(size)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        if(count > this->leftSize || (count == 0 && this->leftSize > 0))
        {
            ThrowDamaged();
        }
        this->leftSize -= count;
        return count;
    }

private:
    NSourcePtr source;
    quint64 leftSize;
};

// open: builds the decoder for one block
template <typename TOpen>
NSourcePtr JoinBlocks(NBlockRanges blocks, bool isSizeExact, TOpen open)
{
    const quint64 blockSize = std::ranges::max_element(blocks, {}, &NBlockRange::size)->size;
    const quint64 count = blocks.size();
    return std::make_unique<NPartSource>(count, blockSize, [blocks = std::move(blocks), isSizeExact, open](quint64 index)
                                         {
                                             const NBlockRange& range = blocks[index];
                                             NSourcePtr source = open(range);
                                             if(isSizeExact)
                                             {
                                                 source = std::make_unique<NSizeCheck>(std::move(source), range.size);
                                             }
                                             return source;
                                         });
}

}

NSourcePtr NStreamSplitter::Open(NPackerKind kind, const NFileReaderPtr& file, const NPackedRange& range)
{
    const auto openPacker = [kind, file, range](const NBlockRange& block)
    {
        NSourcePtr source = NStreamPacker::Open(kind, std::make_unique<NFileSource>(file, range.offset + block.packed.offset, block.packed.size));
        return source;
    };
    NBlockRanges blocks;
    NSourcePtr source;
    switch(kind)
    {
    case NPackerKind::ZSTD:
        blocks = Find(FindZstdFrames, *file, range);
        if(!blocks.empty())
        {
            // Enough frames keep all threads busy. Then more threads for each frame would only cost time.
            const bool hasHelpers = blocks.size() < NSpareThreads::GetMaxCount() / 2;
            source = JoinBlocks(std::move(blocks), false, [file, range, hasHelpers](const NBlockRange& block)
                                {
                                    NSourcePtr decoder = std::make_unique<NZstdDecoder>(MakeInput(std::make_unique<NFileSource>(file, range.offset + block.packed.offset, block.packed.size)), hasHelpers);
                                    return decoder;
                                });
        }
        break;
    case NPackerKind::LZIP:
        blocks = Find(FindLzipMembers, *file, range);
        if(!blocks.empty())
        {
            source = JoinBlocks(std::move(blocks), true, openPacker);
        }
        break;
    case NPackerKind::XZ:
        blocks = Find(FindXzBlocks, *file, range);
        if(!blocks.empty())
        {
            source = JoinBlocks(std::move(blocks), true, [file, range](const NBlockRange& block)
                                {
                                    // The size in the index does not count the padding.
                                    const quint64 offset = range.offset + block.packed.offset;
                                    const quint64 paddedSize = (block.packed.size + 3) / 4 * 4;
                                    NSourcePtr decoder = std::make_unique<NXzDecoder>(MakeInput(std::make_unique<NFileSource>(file, offset, paddedSize)), block.flags);
                                    return decoder;
                                });
        }
        break;
    case NPackerKind::PBZ:
        blocks = Find(FindPbzChunks, *file, range);
        if(!blocks.empty())
        {
            source = JoinBlocks(std::move(blocks), true, [file, range](const NBlockRange& block)
                                {
                                    NSourcePtr decoder = NPbzDecoder::OpenChunk(block.flags[0], std::make_unique<NFileSource>(file, range.offset + block.packed.offset, block.packed.size), block.packed.size, block.size);
                                    return decoder;
                                });
        }
        break;
    case NPackerKind::BZIP2:
        source = NBzip2Splitter::Open(file, range);
        break;
    default:
        break;
    }
    if(!source)
    {
        source = NStreamPacker::Open(kind, std::make_unique<NFileSource>(file, range.offset, range.size));
    }
    return source;
}

NSourcePtr NStreamSplitter::OpenLzma2(const NFileReaderPtr& file, const NPackedRange& range, quint32 dictionarySize)
{
    NBlockRanges blocks = Find(FindLzma2Blocks, *file, range);
    NSourcePtr source;
    if(!blocks.empty())
    {
        source = JoinBlocks(std::move(blocks), true, [file, range, dictionarySize](const NBlockRange& block)
                            {
                                NSourcePtr decoder = std::make_unique<NLzma2Decoder>(MakeInput(std::make_unique<NFileSource>(file, range.offset + block.packed.offset, block.packed.size)),
                                                                                     static_cast<quint32>(std::min<quint64>(dictionarySize, block.size)), true);
                                return decoder;
                            });
    }
    else
    {
        source = std::make_unique<NLzma2Decoder>(MakeInput(std::make_unique<NFileSource>(file, range.offset, range.size)), dictionarySize);
    }
    return source;
}

}
