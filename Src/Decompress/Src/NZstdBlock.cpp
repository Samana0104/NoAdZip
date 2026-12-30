#include "NZstdBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NReverseBits.h"
#include "NWindowDecoder.h"
#include "NZstdTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HEADER_SIZE = 3;
constexpr size_t MIN_SEQUENCE_SIZE = 3; // bytes of data

}

struct NZstdBlock::NKindInfo
{
    std::span<const qint16> defaultCounts;
    unsigned defaultBits;
    unsigned maxBits;
    std::span<const NZstdLengthCode> codes; // empty for offsets
    size_t symbolCount;
};

NZstdBlock::NZstdBlock()
    : packed(PADDING + MAX_SIZE + PADDING)
    , literalBuffer(MAX_SIZE + PADDING)
{
}

bool NZstdBlock::IsLast() const
{
    return this->isLast;
}

void NZstdBlock::Read(NInputBuffer& input, size_t maxBlockSize, NTables& lastTables)
{
    std::array<quint8, HEADER_SIZE> header;
    input.ReadExact(header.data(), header.size());
    const quint32 value = header[0] | (quint32{ header[1] } << 8) | (quint32{ header[2] } << 16);
    this->maxSize = maxBlockSize;
    this->isLast = (value & 1) != 0;
    this->kind = (value >> 1) & 3;
    this->size = value >> 3;
    if(this->size > this->maxSize || this->kind > ZSTD_BLOCK_PACKED)
    {
        ThrowDamaged();
    }

    const quint8* data = this->packed.data() + PADDING;
    const quint8* const dataEnd = data + this->size;
    if(this->kind != ZSTD_BLOCK_PACKED)
    {
        input.ReadExact(this->packed.data() + PADDING, this->kind == ZSTD_BLOCK_RAW ? this->size : 1);
        return;
    }
    input.ReadExact(this->packed.data() + PADDING, this->size);
    this->tables = lastTables;
    data = ReadLiterals(data, dataEnd);
    if(data >= dataEnd)
    {
        ThrowDamaged();
    }

    this->sequenceCount = *data++;
    if(this->sequenceCount >= 128)
    {
        const bool isLong = this->sequenceCount == 255;
        if(dataEnd - data < (isLong ? 2 : 1))
        {
            ThrowDamaged();
        }
        if(isLong)
        {
            this->sequenceCount = qFromLittleEndian<quint16>(data) + ZSTD_LONG_SEQUENCE_COUNT;
            data += 2;
        }
        else
        {
            this->sequenceCount = ((this->sequenceCount - 128) << 8) + *data++;
        }
    }
    if(this->sequenceCount > 0)
    {
        // Every sequence makes at least 3 bytes.
        if(data >= dataEnd || this->sequenceCount * MIN_SEQUENCE_SIZE > this->maxSize)
        {
            ThrowDamaged();
        }
        const quint32 modes = *data++;
        data = ReadTable(NSequenceKind::LITERAL_LENGTH, modes >> 6, data, dataEnd);
        data = ReadTable(NSequenceKind::OFFSET, (modes >> 4) & 3, data, dataEnd);
        data = ReadTable(NSequenceKind::MATCH_LENGTH, (modes >> 2) & 3, data, dataEnd);
        this->sequenceData = data;
        this->sequenceEnd = dataEnd;
    }
    lastTables = this->tables;
}

const quint8* NZstdBlock::ReadLiterals(const quint8* data, const quint8* dataEnd)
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
        if(size > this->maxSize || headerSize + dataSize > left)
        {
            ThrowDamaged();
        }
        data += headerSize;
        this->literalsKind = NLiteralsKind::READY;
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
    if(size > this->maxSize || headerSize + packedSize > left)
    {
        ThrowDamaged();
    }
    data += headerSize;
    const quint8* const dataEndOfLiterals = data + packedSize;
    if(literalsType == ZSTD_LITERALS_SAME_TABLE)
    {
        if(!this->tables.huffman)
        {
            ThrowDamaged();
        }
    }
    else
    {
        const auto huffman = std::make_shared<NZstdHuffman>();
        data = huffman->Read(data, dataEndOfLiterals);
        this->tables.huffman = huffman;
    }
    this->literalsKind = sizeFormat == 0 ? NLiteralsKind::ONE_STREAM : NLiteralsKind::FOUR_STREAMS;
    this->literals = data;
    this->literalsEnd = dataEndOfLiterals;
    this->literalCount = size;
    return dataEndOfLiterals;
}

const NZstdBlock::NKindInfo& NZstdBlock::GetInfo(NSequenceKind kind)
{
    static const std::array<NKindInfo, 3> INFOS{ {
        { ZSTD_DEFAULT_LITERAL_COUNTS, 6, 9, ZSTD_LITERAL_LENGTHS, ZSTD_LITERAL_LENGTHS.size() },
        { ZSTD_DEFAULT_OFFSET_COUNTS, 5, 8, {}, ZSTD_MAX_OFFSET_CODES },
        { ZSTD_DEFAULT_MATCH_COUNTS, 6, 9, ZSTD_MATCH_LENGTHS, ZSTD_MATCH_LENGTHS.size() },
    } };
    return INFOS[static_cast<size_t>(kind)];
}

std::shared_ptr<const NZstdBlock::NSequenceTable> NZstdBlock::MakeTable(NSequenceKind kind, const NFseTable& fse)
{
    const NKindInfo& info = GetInfo(kind);
    const auto table = std::make_shared_for_overwrite<NSequenceTable>();
    table->bits = fse.bits;
    for(size_t state = 0; state < size_t{ 1 } << fse.bits; state++)
    {
        const NFseTable::NEntry& entry = fse.entries[state];
        // An offset code is the number of extra bits.
        const NZstdLengthCode code = kind == NSequenceKind::OFFSET ? NZstdLengthCode{ 1U << entry.symbol, entry.symbol } : info.codes[entry.symbol];
        table->entries[state] = { code.base, entry.nextBase, code.extraBits, entry.bitCount };
    }
    return table;
}

const quint8* NZstdBlock::ReadTable(NSequenceKind kind, quint32 mode, const quint8* data, const quint8* dataEnd)
{
    const NKindInfo& info = GetInfo(kind);
    std::shared_ptr<const NSequenceTable>& table = this->tables.sequences[static_cast<size_t>(kind)];
    NFseTable fse;
    switch(mode)
    {
    case ZSTD_TABLE_PREDEFINED:
        fse.Build(info.defaultBits, info.defaultCounts);
        table = MakeTable(kind, fse);
        break;
    case ZSTD_TABLE_SINGLE:
        if(data >= dataEnd || *data >= info.symbolCount)
        {
            ThrowDamaged();
        }
        fse.entries[0] = { 0, *data, 0 };
        fse.bits = 0;
        table = MakeTable(kind, fse);
        data++;
        break;
    case ZSTD_TABLE_FSE:
        data = fse.Read(info.maxBits, info.symbolCount, data, dataEnd);
        table = MakeTable(kind, fse);
        break;
    default: // ZSTD_TABLE_REPEAT, the table of the block before
        if(!table)
        {
            ThrowDamaged();
        }
        break;
    }
    return data;
}

void NZstdBlock::Unpack()
{
    if(this->kind != ZSTD_BLOCK_PACKED)
    {
        return;
    }
    if(this->literalsKind != NLiteralsKind::READY)
    {
        if(this->literalsKind == NLiteralsKind::ONE_STREAM)
        {
            this->tables.huffman->Decode(this->literals, this->literalsEnd, this->literalBuffer.data(), this->literalCount);
        }
        else
        {
            this->tables.huffman->DecodeFour(this->literals, this->literalsEnd, this->literalBuffer.data(), this->literalCount);
        }
        this->literals = this->literalBuffer.data();
    }
    if(this->sequenceCount > 0)
    {
        UnpackSequences();
    }
}

void NZstdBlock::UnpackSequences()
{
    if(this->sequences.size() < this->sequenceCount)
    {
        this->sequences.resize(this->sequenceCount);
    }
    const NSequenceTable& literalTable = *this->tables.sequences[static_cast<size_t>(NSequenceKind::LITERAL_LENGTH)];
    const NSequenceTable& offsetTable = *this->tables.sequences[static_cast<size_t>(NSequenceKind::OFFSET)];
    const NSequenceTable& matchTable = *this->tables.sequences[static_cast<size_t>(NSequenceKind::MATCH_LENGTH)];
    NReverseBits bits(this->sequenceData, this->sequenceEnd);
    size_t literalState = bits.Take(literalTable.bits);
    size_t offsetState = bits.Take(offsetTable.bits);
    size_t matchState = bits.Take(matchTable.bits);

    // After the extra bits, the next states need at most this many bits.
    constexpr unsigned STATE_BITS = 9 + 9 + 8;
    constexpr unsigned MAX_EXTRA_BITS = NReverseBits::MIN_BITS - STATE_BITS;
    NSequence* sequence = this->sequences.data();
    const NSequence* const last = sequence + this->sequenceCount - 1;
    while(true)
    {
        const NSequenceEntry literalEntry = literalTable.entries[literalState];
        const NSequenceEntry offsetEntry = offsetTable.entries[offsetState];
        const NSequenceEntry matchEntry = matchTable.entries[matchState];
        bits.Fill();
        sequence->offset = offsetEntry.base + static_cast<quint32>(bits.Take(offsetEntry.extraBits));
        if(unsigned{ offsetEntry.extraBits } + matchEntry.extraBits + literalEntry.extraBits > MAX_EXTRA_BITS) [[unlikely]]
        {
            bits.Fill();
        }
        sequence->matchLength = matchEntry.base + static_cast<quint32>(bits.Take(matchEntry.extraBits));
        sequence->literalLength = literalEntry.base + static_cast<quint32>(bits.Take(literalEntry.extraBits));
        if(sequence == last)
        {
            break;
        }
        if(unsigned{ matchEntry.extraBits } + literalEntry.extraBits > MAX_EXTRA_BITS) [[unlikely]]
        {
            bits.Fill();
        }
        literalState = literalEntry.nextBase + bits.Take(literalEntry.bitCount);
        matchState = matchEntry.nextBase + bits.Take(matchEntry.bitCount);
        offsetState = offsetEntry.nextBase + bits.Take(offsetEntry.bitCount);
        sequence++;
    }
    if(bits.GetLeft() != 0)
    {
        ThrowDamaged();
    }
}

size_t NZstdBlock::Write(const quint8* start, quint8* out, NOffsets& lastOffsets) const
{
    const quint8* const data = this->packed.data() + PADDING;
    if(this->kind == ZSTD_BLOCK_RAW)
    {
        std::memcpy(out, data, this->size);
        return this->size;
    }
    if(this->kind == ZSTD_BLOCK_REPEAT)
    {
        std::memset(out, *data, this->size);
        return this->size;
    }

    const quint8* const outStart = out;
    const quint8* const outEnd = out + this->maxSize;
    const quint8* literal = this->literals;
    const quint8* const literalEnd = literal + this->literalCount;
    NOffsets offsets = lastOffsets;
    for(const NSequence& sequence : std::span(this->sequences).first(this->sequenceCount))
    {
        const size_t literalLength = sequence.literalLength;
        const size_t matchLength = sequence.matchLength;
        // Values 1 to 3 stand for one of the last offsets.
        quint32 offset = sequence.offset - 3;
        if(sequence.offset > 3)
        {
            offsets[2] = offsets[1];
            offsets[1] = offsets[0];
            offsets[0] = offset;
        }
        else
        {
            const quint32 rank = sequence.offset - 1 + (literalLength == 0 ? 1 : 0);
            offset = rank < 3 ? offsets[rank] : offsets[0] - 1;
            if(rank > 0)
            {
                offsets[2] = rank > 1 ? offsets[1] : offsets[2];
                offsets[1] = offsets[0];
                offsets[0] = offset;
            }
        }

        if(literalLength > static_cast<size_t>(literalEnd - literal) || literalLength + matchLength > static_cast<size_t>(outEnd - out)) [[unlikely]]
        {
            ThrowDamaged();
        }
        NWindowDecoder::CopyBlocks(out, literal, literalLength);
        literal += literalLength;
        out += literalLength;
        if(offset == 0 || offset > static_cast<size_t>(out - start)) [[unlikely]]
        {
            ThrowDamaged();
        }
        NWindowDecoder::CopyMatchTo(out, offset, matchLength);
        out += matchLength;
    }

    const size_t leftLiterals = static_cast<size_t>(literalEnd - literal);
    if(leftLiterals > static_cast<size_t>(outEnd - out))
    {
        ThrowDamaged();
    }
    std::memcpy(out, literal, leftLiterals);
    out += leftLiterals;
    lastOffsets = offsets;
    return static_cast<size_t>(out - outStart);
}

}
