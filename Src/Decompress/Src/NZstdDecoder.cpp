#include "NZstdDecoder.h"

#include "NZstdTables.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SKIPPABLE_MAGIC = 0x184D2A50; // the lowest 4 bits can have any value
constexpr quint32 SKIPPABLE_MASK = 0xFFFFFFF0;
constexpr size_t MIN_HISTORY = 1024;

quint32 ReadLe24(const quint8* data)
{
    return data[0] | (quint32{ data[1] } << 8) | (quint32{ data[2] } << 16);
}

}

class NZstdDecoder::NReverseBits final
{
public:
    static constexpr unsigned MIN_BITS = 57; // available after Fill

    // The last byte has a 1 bit that marks the end. At least 8 readable bytes must come before the data.
    NReverseBits(const quint8* data, const quint8* dataEnd)
        : start(data)
    {
        if(data >= dataEnd || dataEnd[-1] == 0)
        {
            ThrowDamaged();
        }
        this->pos = dataEnd - sizeof(quint64);
        this->used = static_cast<unsigned>(std::countl_zero(dataEnd[-1])) + 1;
        this->bits = qFromLittleEndian<quint64>(this->pos);
    }

    inline void Fill()
    {
        this->pos -= this->used >> 3;
        this->used &= 7;
        if(this->pos + sizeof(quint64) < this->start) [[unlikely]]
        {
            ThrowDamaged();
        }
        this->bits = qFromLittleEndian<quint64>(this->pos);
    }

    // size may be 0.
    [[nodiscard]] inline size_t Take(unsigned size)
    {
        const size_t value = ((this->bits << (this->used & 63)) >> 1) >> (63 - size);
        this->used += size;
        return value;
    }

    // size must not be 0.
    [[nodiscard]] inline size_t Peek(unsigned size) const
    {
        return (this->bits << (this->used & 63)) >> (64 - size);
    }

    inline void Drop(unsigned size)
    {
        this->used += size;
    }

    // Bits left, negative if too many were read
    [[nodiscard]] ptrdiff_t GetLeft() const
    {
        return (this->pos + sizeof(quint64) - this->start) * 8 - static_cast<ptrdiff_t>(this->used);
    }

private:
    const quint8* start;
    const quint8* pos;
    quint64 bits = 0;
    unsigned used = 0; // bits of bits that were already read, from the top
};

NZstdDecoder::NZstdDecoder(NInputPtr input)
    : NWindowDecoder(MIN_HISTORY, MAX_BLOCK_SIZE)
    , input(std::move(input))
    , packed(PADDING + MAX_BLOCK_SIZE + PADDING)
    , literalBuffer(MAX_BLOCK_SIZE + PADDING)
{
}

void NZstdDecoder::ReadFrameHeader()
{
    quint32 magic = 0;
    while(true)
    {
        if(this->input->IsAtEnd())
        {
            if(this->isFirstFrame)
            {
                ThrowDamaged();
            }
            this->isFinished = true;
            return;
        }
        magic = this->input->ReadLe32();
        if((magic & SKIPPABLE_MASK) != SKIPPABLE_MAGIC)
        {
            break;
        }
        this->input->Skip(this->input->ReadLe32());
        this->isFirstFrame = false;
    }
    if(magic != MAGIC)
    {
        if(this->isFirstFrame)
        {
            ThrowDamaged();
        }
        this->isFinished = true; // something else after the last frame
        return;
    }

    const quint8 descriptor = this->input->ReadU8();
    const bool isSingleSegment = (descriptor & 0x20) != 0;
    if((descriptor & 0x08) != 0)
    {
        ThrowUnsupported(QStringLiteral("Zstandard"));
    }
    this->hasChecksum = (descriptor & 0x04) != 0;

    quint64 windowSize = 0;
    if(!isSingleSegment)
    {
        const quint8 windowCode = this->input->ReadU8();
        const quint64 windowBase = 1ULL << (10 + (windowCode >> 3));
        windowSize = windowBase + windowBase / 8 * (windowCode & 7);
    }
    const quint32 idSizeCode = descriptor & 3;
    quint32 dictionaryId = 0;
    switch(idSizeCode)
    {
    case 1:
        dictionaryId = this->input->ReadU8();
        break;
    case 2:
        dictionaryId = this->input->ReadLe16();
        break;
    case 3:
        dictionaryId = this->input->ReadLe32();
        break;
    default:
        break;
    }
    if(dictionaryId != 0)
    {
        ThrowUnsupported(QStringLiteral("Zstandard dictionary"));
    }
    quint64 contentSize = 0;
    switch(descriptor >> 6)
    {
    case 0:
        contentSize = isSingleSegment ? this->input->ReadU8() : 0;
        break;
    case 1:
        contentSize = this->input->ReadLe16() + 256U;
        break;
    case 2:
        contentSize = this->input->ReadLe32();
        break;
    default:
        contentSize = this->input->ReadLe64();
        break;
    }
    if(isSingleSegment)
    {
        windowSize = contentSize;
    }

    this->maxBlockSize = static_cast<size_t>(std::min<quint64>(windowSize, MAX_BLOCK_SIZE));
    ResetWindow(std::max<quint64>(windowSize, MIN_HISTORY), MAX_BLOCK_SIZE);
    this->contentHash.Reset();
    this->huffmanBits = 0;
    for(NFseTable& table : this->sequenceTables)
    {
        table.isValid = false;
    }
    this->repeatOffsets = { 1, 4, 8 };
    this->isFirstFrame = false;
    this->isLastBlock = false;
    this->isInFrame = true;
}

void NZstdDecoder::FinishFrame()
{
    if(this->hasChecksum && this->input->ReadLe32() != static_cast<quint32>(this->contentHash.GetResult()))
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    this->isInFrame = false;
}

void NZstdDecoder::Decode()
{
    if(!this->isInFrame)
    {
        ReadFrameHeader();
        return; // the window has changed
    }
    if(this->isLastBlock)
    {
        FinishFrame();
        return;
    }

    std::array<quint8, 3> header;
    this->input->ReadExact(header.data(), header.size());
    const quint32 blockHeader = ReadLe24(header.data());
    this->isLastBlock = (blockHeader & 1) != 0;
    const quint32 blockType = (blockHeader >> 1) & 3;
    const size_t size = blockHeader >> 3;
    if(size > this->maxBlockSize)
    {
        ThrowDamaged();
    }

    const size_t start = this->writePos;
    switch(blockType)
    {
    case ZSTD_BLOCK_RAW:
        this->input->ReadExact(this->window + start, size);
        this->writePos += size;
        break;
    case ZSTD_BLOCK_REPEAT:
        std::memset(this->window + start, this->input->ReadU8(), size);
        this->writePos += size;
        break;
    case ZSTD_BLOCK_PACKED:
    {
        quint8* const data = this->packed.data() + PADDING;
        this->input->ReadExact(data, size);
        DecodeBlock(data, data + size);
        break;
    }
    default:
        ThrowDamaged();
    }
    if(this->hasChecksum)
    {
        this->contentHash.Update(this->window + start, this->writePos - start);
    }
}

void NZstdDecoder::DecodeBlock(const quint8* data, const quint8* dataEnd)
{
    data = ReadLiterals(data, dataEnd);
    if(data >= dataEnd)
    {
        ThrowDamaged();
    }

    size_t sequenceCount = *data++;
    if(sequenceCount >= 128)
    {
        const bool isLong = sequenceCount == 255;
        if(dataEnd - data < (isLong ? 2 : 1))
        {
            ThrowDamaged();
        }
        if(isLong)
        {
            sequenceCount = qFromLittleEndian<quint16>(data) + ZSTD_LONG_SEQUENCE_COUNT;
            data += 2;
        }
        else
        {
            sequenceCount = ((sequenceCount - 128) << 8) + *data++;
        }
    }
    if(sequenceCount == 0)
    {
        std::memcpy(this->window + this->writePos, this->literals, this->literalCount);
        this->writePos += this->literalCount;
        return;
    }

    if(data >= dataEnd)
    {
        ThrowDamaged();
    }
    const quint32 modes = *data++;
    data = ReadSequenceTable(NSequenceKind::LITERAL_LENGTH, modes >> 6, data, dataEnd);
    data = ReadSequenceTable(NSequenceKind::OFFSET, (modes >> 4) & 3, data, dataEnd);
    data = ReadSequenceTable(NSequenceKind::MATCH_LENGTH, (modes >> 2) & 3, data, dataEnd);
    RunSequences(data, dataEnd, sequenceCount);
}

const quint8* NZstdDecoder::ReadLiterals(const quint8* data, const quint8* dataEnd)
{
    if(data >= dataEnd)
    {
        ThrowDamaged();
    }
    const quint32 literalsType = data[0] & 3;
    const quint32 sizeFormat = (data[0] >> 2) & 3;
    const size_t left = static_cast<size_t>(dataEnd - data);
    // The bytes after the block are readable, so only the final sizes need checks.
    const quint64 header = qFromLittleEndian<quint64>(data);

    if(literalsType == ZSTD_LITERALS_RAW || literalsType == ZSTD_LITERALS_REPEAT)
    {
        size_t headerSize = 1;
        size_t size = (header >> 3) & 0x1F;
        if(sizeFormat == 1)
        {
            headerSize = 2;
            size = (header >> 4) & 0xFFF;
        }
        else if(sizeFormat == 3)
        {
            headerSize = 3;
            size = (header >> 4) & 0xFFFFF;
        }
        const size_t dataSize = literalsType == ZSTD_LITERALS_RAW ? size : 1;
        if(size > this->maxBlockSize || headerSize + dataSize > left)
        {
            ThrowDamaged();
        }
        data += headerSize;
        this->literalCount = size;
        if(literalsType == ZSTD_LITERALS_RAW)
        {
            this->literals = data;
        }
        else
        {
            std::memset(this->literalBuffer.data(), *data, size);
            this->literals = this->literalBuffer.data();
        }
        return data + dataSize;
    }

    const unsigned sizeBits = sizeFormat < 2 ? 10 : 6 + 4 * sizeFormat; // 10, 10, 14, 18
    const size_t headerSize = (4 + 2 * sizeBits + 7) / 8;
    const size_t size = (header >> 4) & ((1U << sizeBits) - 1);
    const size_t packedSize = (header >> (4 + sizeBits)) & ((1U << sizeBits) - 1);
    if(size > this->maxBlockSize || headerSize + packedSize > left)
    {
        ThrowDamaged();
    }
    data += headerSize;
    const quint8* const literalsEnd = data + packedSize;
    if(literalsType == ZSTD_LITERALS_SAME_TABLE)
    {
        if(this->huffmanBits == 0)
        {
            ThrowDamaged();
        }
    }
    else
    {
        data = ReadHuffmanTable(data, literalsEnd);
    }
    if(sizeFormat == 0)
    {
        DecodeHuffman(data, literalsEnd, this->literalBuffer.data(), size);
    }
    else
    {
        DecodeFourHuffman(data, literalsEnd, this->literalBuffer.data(), size);
    }
    this->literals = this->literalBuffer.data();
    this->literalCount = size;
    return literalsEnd;
}

size_t NZstdDecoder::ReadWeights(const quint8* data, const quint8* dataEnd, std::span<quint8> weights)
{
    NFseTable table;
    data = ReadFseTable(table, ZSTD_MAX_WEIGHT_TABLE_BITS, MAX_HUFFMAN_BITS + 1, data, dataEnd);
    NReverseBits bits(data, dataEnd);
    size_t firstState = bits.Take(table.bits);
    size_t secondState = bits.Take(table.bits);
    size_t count = 0;
    // The two states take turns until the bits run out.
    while(count + 2 <= weights.size())
    {
        bits.Fill();
        const NFseEntry& entry = table.entries[firstState];
        weights[count++] = entry.symbol;
        firstState = entry.nextBase + bits.Take(entry.bitCount);
        if(bits.GetLeft() < 0)
        {
            weights[count++] = table.entries[secondState].symbol;
            return count;
        }
        std::swap(firstState, secondState);
    }
    ThrowDamaged();
}

const quint8* NZstdDecoder::ReadHuffmanTable(const quint8* data, const quint8* dataEnd)
{
    if(data >= dataEnd)
    {
        ThrowDamaged();
    }
    std::array<quint8, MAX_HUFFMAN_SYMBOLS + 1> weights{};
    const size_t header = *data++;
    size_t count = 0;
    if(header < 128)
    {
        if(header > static_cast<size_t>(dataEnd - data))
        {
            ThrowDamaged();
        }
        count = ReadWeights(data, data + header, std::span(weights).first(MAX_HUFFMAN_SYMBOLS - 1));
        data += header;
    }
    else
    {
        count = header - 127;
        const size_t bytes = (count + 1) / 2;
        if(bytes > static_cast<size_t>(dataEnd - data))
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < count; index++)
        {
            weights[index] = index % 2 == 0 ? data[index / 2] >> 4 : data[index / 2] & 15;
        }
        data += bytes;
    }

    // The weight of the last symbol is not stored: it fills up the rest of the table.
    quint32 sum = 0;
    for(size_t index = 0; index < count; index++)
    {
        if(weights[index] > MAX_HUFFMAN_BITS)
        {
            ThrowDamaged();
        }
        sum += (1U << weights[index]) >> 1;
    }
    const unsigned tableBits = static_cast<unsigned>(std::bit_width(sum));
    if(sum == 0 || tableBits > MAX_HUFFMAN_BITS)
    {
        ThrowDamaged();
    }
    const quint32 rest = (1U << tableBits) - sum;
    if(!std::has_single_bit(rest))
    {
        ThrowDamaged();
    }
    weights[count++] = static_cast<quint8>(std::bit_width(rest));

    // Symbols with a small weight have long codes and come first.
    size_t slot = 0;
    for(unsigned weight = 1; weight <= tableBits; weight++)
    {
        const NHuffmanEntry entry{ 0, static_cast<quint8>(tableBits + 1 - weight) };
        for(size_t symbol = 0; symbol < count; symbol++)
        {
            if(weights[symbol] == weight)
            {
                const size_t repeat = size_t{ 1 } << (weight - 1);
                std::fill_n(this->huffmanTable.begin() + static_cast<ptrdiff_t>(slot), repeat, NHuffmanEntry{ static_cast<quint8>(symbol), entry.bitCount });
                slot += repeat;
            }
        }
    }
    this->huffmanBits = tableBits;
    return data;
}

void NZstdDecoder::DecodeHuffman(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const
{
    constexpr size_t STEP = 5; // symbols that fit in the bits of one Fill
    static_assert(STEP * MAX_HUFFMAN_BITS <= NReverseBits::MIN_BITS);
    NReverseBits bits(data, dataEnd);
    const quint8* const outEnd = out + size;
    while(out < outEnd)
    {
        bits.Fill();
        const size_t count = std::min(STEP, static_cast<size_t>(outEnd - out));
        for(size_t index = 0; index < count; index++)
        {
            const NHuffmanEntry entry = this->huffmanTable[bits.Peek(this->huffmanBits)];
            bits.Drop(entry.bitCount);
            *out++ = entry.symbol;
        }
    }
    if(bits.GetLeft() != 0)
    {
        ThrowDamaged();
    }
}

void NZstdDecoder::DecodeFourHuffman(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const
{
    constexpr size_t STREAM_COUNT = 4;
    constexpr size_t JUMP_TABLE_SIZE = 6; // sizes of the first three streams
    constexpr size_t STEP = 5;
    if(dataEnd - data < static_cast<ptrdiff_t>(JUMP_TABLE_SIZE + STREAM_COUNT) || size < JUMP_TABLE_SIZE)
    {
        ThrowDamaged();
    }
    const size_t firstSize = qFromLittleEndian<quint16>(data);
    const size_t secondSize = qFromLittleEndian<quint16>(data + 2);
    const size_t thirdSize = qFromLittleEndian<quint16>(data + 4);
    data += JUMP_TABLE_SIZE;
    if(firstSize + secondSize + thirdSize >= static_cast<size_t>(dataEnd - data))
    {
        ThrowDamaged();
    }
    const quint8* const secondData = data + firstSize;
    const quint8* const thirdData = secondData + secondSize;
    const quint8* const lastData = thirdData + thirdSize;
    const size_t segment = (size + STREAM_COUNT - 1) / STREAM_COUNT;
    if(segment * (STREAM_COUNT - 1) > size)
    {
        ThrowDamaged();
    }

    // Decode the streams side by side, so the processor can work on all of them at once.
    NReverseBits first(data, secondData);
    NReverseBits second(secondData, thirdData);
    NReverseBits third(thirdData, lastData);
    NReverseBits last(lastData, dataEnd);
    const NHuffmanEntry* const table = this->huffmanTable.data();
    const unsigned tableBits = this->huffmanBits;
    const auto decode = [table, tableBits](NReverseBits& bits, quint8& symbol)
    {
        const NHuffmanEntry entry = table[bits.Peek(tableBits)];
        bits.Drop(entry.bitCount);
        symbol = entry.symbol;
    };
    const size_t lastSize = size - segment * (STREAM_COUNT - 1);
    size_t index = 0;
    for(; index + STEP <= lastSize; index += STEP)
    {
        first.Fill();
        second.Fill();
        third.Fill();
        last.Fill();
        for(size_t step = 0; step < STEP; step++)
        {
            decode(first, out[index + step]);
            decode(second, out[segment + index + step]);
            decode(third, out[2 * segment + index + step]);
            decode(last, out[3 * segment + index + step]);
        }
    }
    for(; index < segment; index++)
    {
        first.Fill();
        second.Fill();
        third.Fill();
        decode(first, out[index]);
        decode(second, out[segment + index]);
        decode(third, out[2 * segment + index]);
        if(index < lastSize)
        {
            last.Fill();
            decode(last, out[3 * segment + index]);
        }
    }
    if(first.GetLeft() != 0 || second.GetLeft() != 0 || third.GetLeft() != 0 || last.GetLeft() != 0)
    {
        ThrowDamaged();
    }
}

void NZstdDecoder::BuildFseTable(NFseTable& table, unsigned bits, std::span<const qint16> counts)
{
    const size_t size = size_t{ 1 } << bits;
    std::array<quint16, MAX_HUFFMAN_SYMBOLS> nextStates{};
    // Symbols with a probability below 1 get one state at the end.
    size_t highest = size;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        if(counts[symbol] == -1)
        {
            highest--;
            table.entries[highest].symbol = static_cast<quint8>(symbol);
            nextStates[symbol] = 1;
        }
        else
        {
            nextStates[symbol] = static_cast<quint16>(counts[symbol]);
        }
    }

    // The other symbols are spread over the table.
    const size_t step = (size >> 1) + (size >> 3) + 3;
    size_t position = 0;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        for(qint16 index = 0; index < counts[symbol]; index++)
        {
            table.entries[position].symbol = static_cast<quint8>(symbol);
            do
            {
                position = (position + step) & (size - 1);
            } while(position >= highest);
        }
    }

    for(size_t state = 0; state < size; state++)
    {
        NFseEntry& entry = table.entries[state];
        const quint32 next = nextStates[entry.symbol]++;
        entry.bitCount = static_cast<quint8>(bits + 1 - static_cast<unsigned>(std::bit_width(next)));
        entry.nextBase = static_cast<quint16>((next << entry.bitCount) - size);
    }
    table.bits = bits;
    table.isValid = true;
}

const quint8* NZstdDecoder::ReadFseTable(NFseTable& table, unsigned maxBits, size_t maxSymbols, const quint8* data, const quint8* dataEnd)
{
    size_t bitPos = 0;
    const size_t bitEnd = static_cast<size_t>(dataEnd - data) * 8;
    const auto peek = [data, &bitPos, bitEnd](unsigned size) -> quint32
    {
        // The padding after the block makes this safe for one position past the end.
        if(bitPos > bitEnd)
        {
            ThrowDamaged();
        }
        return static_cast<quint32>(qFromLittleEndian<quint64>(data + bitPos / 8) >> (bitPos % 8)) & ((1U << size) - 1);
    };

    const unsigned bits = peek(4) + 5;
    bitPos += 4;
    if(bits > maxBits)
    {
        ThrowDamaged();
    }
    std::array<qint16, MAX_HUFFMAN_SYMBOLS> counts{};
    qint32 left = 1 << bits;
    size_t symbol = 0;
    while(left > 0)
    {
        if(symbol >= maxSymbols)
        {
            ThrowDamaged();
        }
        // Values from 0 to left + 1. The smaller ones use one bit less.
        const unsigned valueBits = static_cast<unsigned>(std::bit_width(static_cast<quint32>(left + 1)));
        const quint32 shortCount = (1U << valueBits) - 1 - static_cast<quint32>(left + 1);
        const quint32 lowMask = (1U << (valueBits - 1)) - 1;
        quint32 value = peek(valueBits);
        if((value & lowMask) < shortCount)
        {
            value &= lowMask;
            bitPos += valueBits - 1;
        }
        else
        {
            if(value > lowMask)
            {
                value -= shortCount;
            }
            bitPos += valueBits;
        }
        const qint32 count = static_cast<qint32>(value) - 1;
        counts[symbol++] = static_cast<qint16>(count);
        left -= std::abs(count);
        if(count == 0)
        {
            quint32 zeros = 3;
            while(zeros == 3)
            {
                zeros = peek(2);
                bitPos += 2;
                symbol += zeros;
                if(symbol > maxSymbols)
                {
                    ThrowDamaged();
                }
            }
        }
    }
    if(left < 0 || bitPos > bitEnd)
    {
        ThrowDamaged();
    }
    BuildFseTable(table, bits, std::span<const qint16>(counts).first(symbol));
    return data + (bitPos + 7) / 8;
}

const quint8* NZstdDecoder::ReadSequenceTable(NSequenceKind kind, quint32 mode, const quint8* data, const quint8* dataEnd)
{
    struct NKindInfo
    {
        std::span<const qint16> defaultCounts;
        unsigned defaultBits;
        unsigned maxBits;
        size_t symbolCount;
    };
    const std::array<NKindInfo, 3> infos{ {
        { ZSTD_DEFAULT_LITERAL_COUNTS, 6, 9, ZSTD_LITERAL_LENGTHS.size() },
        { ZSTD_DEFAULT_OFFSET_COUNTS, 5, 8, ZSTD_MAX_OFFSET_CODES },
        { ZSTD_DEFAULT_MATCH_COUNTS, 6, 9, ZSTD_MATCH_LENGTHS.size() },
    } };
    const NKindInfo& info = infos[static_cast<size_t>(kind)];
    NFseTable& table = this->sequenceTables[static_cast<size_t>(kind)];
    switch(mode)
    {
    case ZSTD_TABLE_PREDEFINED:
        BuildFseTable(table, info.defaultBits, info.defaultCounts);
        break;
    case ZSTD_TABLE_SINGLE:
        if(data >= dataEnd || *data >= info.symbolCount)
        {
            ThrowDamaged();
        }
        table.entries[0] = { 0, *data, 0 };
        table.bits = 0;
        table.isValid = true;
        data++;
        break;
    case ZSTD_TABLE_FSE:
        data = ReadFseTable(table, info.maxBits, info.symbolCount, data, dataEnd);
        break;
    default: // ZSTD_TABLE_REPEAT, the table of the block before
        if(!table.isValid)
        {
            ThrowDamaged();
        }
        break;
    }
    return data;
}

void NZstdDecoder::RunSequences(const quint8* data, const quint8* dataEnd, size_t sequenceCount)
{
    using NCopyBlock = std::array<quint8, 16>;
    const NFseEntry* const literalTable = this->sequenceTables[static_cast<size_t>(NSequenceKind::LITERAL_LENGTH)].entries.data();
    const NFseEntry* const offsetTable = this->sequenceTables[static_cast<size_t>(NSequenceKind::OFFSET)].entries.data();
    const NFseEntry* const matchTable = this->sequenceTables[static_cast<size_t>(NSequenceKind::MATCH_LENGTH)].entries.data();

    NReverseBits bits(data, dataEnd);
    size_t literalState = bits.Take(this->sequenceTables[static_cast<size_t>(NSequenceKind::LITERAL_LENGTH)].bits);
    size_t offsetState = bits.Take(this->sequenceTables[static_cast<size_t>(NSequenceKind::OFFSET)].bits);
    size_t matchState = bits.Take(this->sequenceTables[static_cast<size_t>(NSequenceKind::MATCH_LENGTH)].bits);

    quint8* const start = this->window;
    quint8* out = start + this->writePos;
    const quint8* const outEnd = out + this->maxBlockSize;
    const quint8* literal = this->literals;
    const quint8* const literalEnd = literal + this->literalCount;
    std::array<quint32, 3> offsets = this->repeatOffsets;

    for(size_t index = 0; index < sequenceCount; index++)
    {
        const NFseEntry literalEntry = literalTable[literalState];
        const NFseEntry offsetEntry = offsetTable[offsetState];
        const NFseEntry matchEntry = matchTable[matchState];
        const NZstdLengthCode literalCode = ZSTD_LITERAL_LENGTHS[literalEntry.symbol];
        const NZstdLengthCode matchCode = ZSTD_MATCH_LENGTHS[matchEntry.symbol];

        bits.Fill();
        const quint32 offsetValue = static_cast<quint32>((quint64{ 1 } << offsetEntry.symbol) + bits.Take(offsetEntry.symbol));
        bits.Fill();
        const size_t matchLength = matchCode.base + bits.Take(matchCode.extraBits);
        const size_t literalLength = literalCode.base + bits.Take(literalCode.extraBits);
        if(index + 1 < sequenceCount)
        {
            bits.Fill();
            literalState = literalEntry.nextBase + bits.Take(literalEntry.bitCount);
            matchState = matchEntry.nextBase + bits.Take(matchEntry.bitCount);
            offsetState = offsetEntry.nextBase + bits.Take(offsetEntry.bitCount);
        }

        // Values 1 to 3 stand for one of the last offsets.
        quint32 offset = 0;
        if(offsetValue > 3)
        {
            offset = offsetValue - 3;
            offsets[2] = offsets[1];
            offsets[1] = offsets[0];
            offsets[0] = offset;
        }
        else
        {
            const quint32 rank = offsetValue - 1 + (literalLength == 0 ? 1 : 0);
            if(rank == 0)
            {
                offset = offsets[0];
            }
            else
            {
                offset = rank < 3 ? offsets[rank] : offsets[0] - 1;
                if(rank > 1)
                {
                    offsets[2] = offsets[1];
                }
                offsets[1] = offsets[0];
                offsets[0] = offset;
            }
        }

        if(literalLength > static_cast<size_t>(literalEnd - literal) || literalLength + matchLength > static_cast<size_t>(outEnd - out)) [[unlikely]]
        {
            ThrowDamaged();
        }
        const quint8* from = literal;
        quint8* to = out;
        literal += literalLength;
        out += literalLength;
        do
        {
            NCopyBlock block;
            std::memcpy(&block, from, sizeof(block));
            std::memcpy(to, &block, sizeof(block));
            from += sizeof(block);
            to += sizeof(block);
        } while(to < out);
        if(offset == 0 || offset > static_cast<size_t>(out - start)) [[unlikely]]
        {
            ThrowDamaged();
        }
        CopyMatchTo(out, offset, matchLength);
        out += matchLength;
    }
    if(bits.GetLeft() != 0)
    {
        ThrowDamaged();
    }

    const size_t leftLiterals = static_cast<size_t>(literalEnd - literal);
    if(leftLiterals > static_cast<size_t>(outEnd - out))
    {
        ThrowDamaged();
    }
    std::memcpy(out, literal, leftLiterals);
    out += leftLiterals;
    this->repeatOffsets = offsets;
    this->writePos = static_cast<size_t>(out - start);
}

}
