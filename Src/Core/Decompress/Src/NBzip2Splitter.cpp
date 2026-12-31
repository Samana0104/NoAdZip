#include "NBzip2Splitter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NFileSource.h"
#include "NMemorySource.h"
#include "NSystemMemory.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_MAGIC = 0x314159265359;
constexpr quint64 END_MAGIC = 0x177245385090;
constexpr unsigned MAGIC_BITS = 48;
constexpr quint64 STREAM_HEADER_SIZE = 4; // "BZh" and the level
constexpr quint64 TYPICAL_BLOCK_SIZE = NBzip2Block::MAX_LEVEL * NBzip2Block::SIZE_PER_LEVEL;

// For each value of one byte: a bit for each shift with which one of the magic numbers has that byte.
constexpr std::array<quint8, 256> MakeShiftTable(size_t byte)
{
    std::array<quint8, 256> table{};
    for(const quint64 magic : { BLOCK_MAGIC, END_MAGIC })
    {
        for(unsigned shift = 0; shift < 8; shift++)
        {
            table[(magic >> (MAGIC_BITS - 8 - 8 * byte + shift)) & 0xFF] |= static_cast<quint8>(1U << shift);
        }
    }
    return table;
}

constexpr std::array<quint8, 256> THIRD_BYTE_SHIFTS = MakeShiftTable(2);
constexpr std::array<quint8, 256> FOURTH_BYTE_SHIFTS = MakeShiftTable(3);

bool IsStreamHeader(const QByteArray& data, qsizetype offset)
{
    const bool hasBytes = offset + static_cast<qsizetype>(STREAM_HEADER_SIZE) <= data.size();
    return hasBytes && data.sliced(offset).startsWith("BZh") && data.at(offset + 3) >= '1' && data.at(offset + 3) <= '9';
}

// Every thread reads a table with a link for each byte of its block, in random order. When the tables do not fit in the cache
// together, more threads only wait for the memory. They would be slower and use much more of the processor.
size_t GetMaxAhead(const QByteArray& header)
{
    constexpr quint64 MIN_AHEAD = 4; // The memory alone is fast enough for these.
    const quint64 level = IsStreamHeader(header, 0) ? static_cast<quint64>(header.at(3) - '0') : NBzip2Block::MAX_LEVEL;
    const quint64 tableSize = level * NBzip2Block::SIZE_PER_LEVEL * sizeof(quint32);
    const quint64 count = std::max(MIN_AHEAD, NSystemMemory::GetCacheSize() / tableSize);
    return static_cast<size_t>(count);
}

}

NBzip2Splitter::NBzip2Splitter(NFileReaderPtr file, const NPackedRange& range)
    : file(std::move(file))
    , range(range)
    , chain(std::make_shared<NChain>())
    , pool(std::make_shared<NPool>())
{
    this->chain->expectedBit = STREAM_HEADER_SIZE * 8;
}

NSourcePtr NBzip2Splitter::Open(const NFileReaderPtr& file, const NPackedRange& range)
{
    const auto splitter = std::make_shared<NBzip2Splitter>(file, range);
    const auto next = [splitter]
    {
        NBlockSource::NWork work = splitter->MakeNext();
        return work;
    };
    NSourcePtr source = std::make_unique<NBlockSource>(2 * TYPICAL_BLOCK_SIZE, next, GetMaxAhead(file->Peek(range.offset, STREAM_HEADER_SIZE)));
    return source;
}

std::optional<NBzip2Splitter::NMark> NBzip2Splitter::FindMark()
{
    constexpr qsizetype READ_SIZE = 256 * 1024;
    constexpr qsizetype MAX_BUFFER = 64 * 1024 * 1024; // blocks are never that large
    std::optional<NMark> found;
    while(!found)
    {
        const auto* const data = reinterpret_cast<const quint8*>(this->buffer.constData());
        const quint64 size = static_cast<quint64>(this->buffer.size());
        quint64 index = this->searchOffset - this->bufferOffset;
        for(; index + sizeof(quint64) <= size && !found; index++)
        {
            unsigned shifts = THIRD_BYTE_SHIFTS[data[index + 2]] & FOURTH_BYTE_SHIFTS[data[index + 3]];
            while(shifts != 0 && !found)
            {
                const auto shift = static_cast<unsigned>(std::countr_zero(shifts));
                shifts &= shifts - 1;
                const quint64 value = (qFromBigEndian<quint64>(data + index) << shift) >> (64 - MAGIC_BITS);
                if(value == BLOCK_MAGIC || value == END_MAGIC)
                {
                    found = NMark{ (this->bufferOffset + index) * 8 + shift, value == END_MAGIC };
                }
            }
        }
        this->searchOffset = this->bufferOffset + index;
        if(!found)
        {
            const quint64 readOffset = this->bufferOffset + size;
            const quint64 count = std::min<quint64>(READ_SIZE, this->range.size - readOffset);
            if(count == 0)
            {
                break;
            }
            if(this->buffer.size() > MAX_BUFFER)
            {
                ThrowDamaged();
            }
            this->buffer += this->file->ReadBlock(this->range.offset + readOffset, count);
        }
    }
    return found;
}

NBzip2Splitter::NResult NBzip2Splitter::Decode(NPool& pool, NSourcePtr source, unsigned startBit)
{
    std::unique_ptr<NBzip2Block> decoder;
    {
        const std::scoped_lock lock(pool.mutex);
        if(!pool.decoders.empty())
        {
            decoder = std::move(pool.decoders.back());
            pool.decoders.pop_back();
        }
    }
    if(!decoder)
    {
        decoder = std::make_unique<NBzip2Block>();
    }

    NResult result;
    try
    {
        NInputBuffer input(std::move(source));
        NMsbBitReader bits(input);
        if(startBit > 0)
        {
            static_cast<void>(bits.Read(startBit));
        }
        static_cast<void>(bits.Read(MAGIC_BITS / 2));
        static_cast<void>(bits.Read(MAGIC_BITS / 2));
        bits.Fill();
        result.crc = bits.Peek(32);
        decoder->Decode(bits, NBzip2Block::MAX_LEVEL, true, result.data);
        bits.CheckEnd();
        result.endBit = bits.GetBitOffset();
    }
    catch(const NArchiveError&)
    {
        result.error = std::current_exception();
    }
    const std::scoped_lock lock(pool.mutex);
    pool.decoders.push_back(std::move(decoder));
    return result;
}

NBlockSource::NBlock NBzip2Splitter::CheckBlock(NPool& pool, NChain& chain, NResult& result, quint64 startBit, const NFileReaderPtr& file, const NPackedRange& range)
{
    if(chain.isFinished || startBit < chain.expectedBit)
    {
        return {}; // not a real block, but data of another one
    }
    if(startBit > chain.expectedBit)
    {
        ThrowDamaged();
    }
    const quint64 offset = startBit / 8;
    if(result.error)
    {
        // The data was too short if the magic number appears in the block. Try again without a limit.
        result = Decode(pool, std::make_unique<NFileSource>(file, range.offset + offset, range.size - offset), startBit % 8);
    }
    if(result.error)
    {
        std::rethrow_exception(result.error);
    }
    chain.expectedBit = offset * 8 + result.endBit;
    chain.streamCrc = std::rotl(chain.streamCrc, 1) ^ result.crc;
    return std::move(result.data);
}

void NBzip2Splitter::CheckEnd(NChain& chain, quint64 startBit, const QByteArray& data)
{
    if(chain.isFinished || startBit < chain.expectedBit)
    {
        return;
    }
    NInputBuffer input(std::make_unique<NMemorySource>(data));
    NMsbBitReader bits(input);
    if(startBit % 8 > 0)
    {
        static_cast<void>(bits.Read(startBit % 8));
    }
    static_cast<void>(bits.Read(MAGIC_BITS / 2));
    static_cast<void>(bits.Read(MAGIC_BITS / 2));
    const quint32 crc = bits.Read(32);
    bits.CheckEnd();
    if(startBit > chain.expectedBit)
    {
        ThrowDamaged();
    }
    if(crc != chain.streamCrc)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    // Another stream can follow.
    const quint64 endOffset = (bits.GetBitOffset() + 7) / 8;
    chain.isFinished = !IsStreamHeader(data, static_cast<qsizetype>(endOffset));
    chain.streamCrc = 0;
    chain.expectedBit = (startBit / 8 + endOffset + STREAM_HEADER_SIZE) * 8;
}

NBlockSource::NWork NBzip2Splitter::MakeNext()
{
    if(this->isAtEnd)
    {
        return {};
    }
    if(!this->mark)
    {
        this->mark = FindMark();
    }
    if(!this->mark)
    {
        this->isAtEnd = true;
        return [chain = this->chain]
        {
            return [chain]
            {
                if(!chain->isFinished)
                {
                    ThrowDamaged();
                }
                return NBlockSource::NBlock();
            };
        };
    }

    const NMark current = *this->mark;
    const quint64 offset = current.bitOffset / 8;
    this->mark = FindMark();
    const quint64 endOffset = this->mark ? this->mark->bitOffset / 8 + 1 : this->bufferOffset + static_cast<quint64>(this->buffer.size());
    const QByteArray data = this->buffer.mid(static_cast<qsizetype>(offset - this->bufferOffset), static_cast<qsizetype>(endOffset - offset));
    if(this->mark)
    {
        const quint64 nextOffset = this->mark->bitOffset / 8;
        this->buffer.remove(0, static_cast<qsizetype>(nextOffset - this->bufferOffset));
        this->bufferOffset = nextOffset;
    }

    NBlockSource::NWork work;
    if(current.isEnd)
    {
        work = [chain = this->chain, current, data]
        {
            return [chain, current, data]
            {
                CheckEnd(*chain, current.bitOffset, data);
                return NBlockSource::NBlock();
            };
        };
    }
    else
    {
        work = [chain = this->chain, pool = this->pool, file = this->file, range = this->range, current, data]
        {
            const auto result = std::make_shared<NResult>(Decode(*pool, std::make_unique<NMemorySource>(data), current.bitOffset % 8));
            return [chain, pool, file, range, current, result]
            {
                NBlockSource::NBlock block = CheckBlock(*pool, *chain, *result, current.bitOffset, file, range);
                return block;
            };
        };
    }
    return work;
}

}
