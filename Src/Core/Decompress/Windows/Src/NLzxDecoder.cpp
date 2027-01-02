#include "NLzxDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MIN_WINDOW_BITS = 15;
constexpr unsigned MAX_WINDOW_BITS = 21;
constexpr size_t MIN_MATCH = 2;
constexpr size_t LONG_LENGTH = 7; // longer matches need the second table
constexpr size_t MAX_MATCH = MIN_MATCH + LONG_LENGTH + 249;
constexpr size_t REPEAT_COUNT = 3;
constexpr unsigned MAX_EXTRA_BITS = 17;

// The number of position slots for windows of 2^15 to 2^21 bytes
constexpr std::array<size_t, MAX_WINDOW_BITS - MIN_WINDOW_BITS + 1> SLOT_COUNTS{ 30, 32, 34, 36, 38, 42, 50 };

constexpr unsigned GetExtraBits(size_t slot)
{
    return slot < 4 ? 0 : std::min<unsigned>(static_cast<unsigned>(slot / 2 - 1), MAX_EXTRA_BITS);
}

constexpr auto SLOT_BASES = []
{
    std::array<quint32, 51> bases{};
    for(size_t slot = 1; slot < bases.size(); slot++)
    {
        bases[slot] = bases[slot - 1] + (1U << GetExtraBits(slot - 1));
    }
    return bases;
}();

size_t GetSlotCount(unsigned windowBits)
{
    if(windowBits < MIN_WINDOW_BITS || windowBits > MAX_WINDOW_BITS)
    {
        ThrowDamaged();
    }
    return SLOT_COUNTS[windowBits - MIN_WINDOW_BITS];
}

}

NLzxDecoder::NLzxDecoder(NInputPtr input, const NLzxStyle& style, quint64 size)
    : NWindowDecoder(quint64{ 1 } << std::min(style.windowBits, MAX_WINDOW_BITS), style.isImage ? static_cast<size_t>(size) : FRAME_SIZE)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
    , style(style)
    , slotCount(GetSlotCount(style.windowBits))
    , frameLeft(style.isImage ? static_cast<size_t>(size) : FRAME_SIZE)
{
    static_assert(MAX_MATCH <= FRAME_SIZE);
}

quint32 NLzxDecoder::GetTranslationSize() const
{
    return this->translationSize;
}

void NLzxDecoder::ReadHeader()
{
    if(this->style.isImage)
    {
        constexpr quint32 IMAGE_TRANSLATION_SIZE = 12000000;
        this->translationSize = IMAGE_TRANSLATION_SIZE;
    }
    else if(this->bits.Read(1) != 0)
    {
        this->translationSize = this->bits.Read(32);
    }
    this->isStarted = true;
}

void NLzxDecoder::ReadLengths(quint8* lengths, size_t count)
{
    constexpr size_t PRE_SYMBOLS = 20;
    constexpr quint32 LENGTH_VALUES = 17;
    std::array<quint8, PRE_SYMBOLS> preLengths;
    for(quint8& length : preLengths)
    {
        length = static_cast<quint8>(this->bits.Read(4));
    }
    NHuffmanTable<PRE_SYMBOLS, 8, 15> table;
    table.Build(preLengths.data(), preLengths.size());

    // Lengths are stored as differences to the previous block.
    const auto applyDelta = [](quint8 old, quint32 symbol)
    {
        return static_cast<quint8>((old + LENGTH_VALUES - symbol) % LENGTH_VALUES);
    };
    size_t index = 0;
    while(index < count)
    {
        this->bits.Fill();
        const quint32 symbol = table.Decode(this->bits);
        size_t repeat = 1;
        quint8 value = 0;
        if(symbol < LENGTH_VALUES)
        {
            value = applyDelta(lengths[index], symbol);
        }
        else if(symbol == 17)
        {
            repeat = 4 + this->bits.Take(4);
        }
        else if(symbol == 18)
        {
            repeat = 20 + this->bits.Take(5);
        }
        else
        {
            repeat = 4 + this->bits.Take(1);
            const quint32 next = table.Decode(this->bits);
            if(next >= LENGTH_VALUES)
            {
                ThrowDamaged();
            }
            value = applyDelta(lengths[index], next);
        }
        if(repeat > count - index)
        {
            ThrowDamaged();
        }
        std::fill_n(lengths + index, repeat, value);
        index += repeat;
    }
    this->bits.CheckEnd();
}

size_t NLzxDecoder::ReadBlockSize()
{
    size_t size = FRAME_SIZE;
    if(!this->style.isImage)
    {
        size = this->bits.Read(24);
    }
    else if(this->bits.Read(1) == 0)
    {
        size = this->bits.Read(this->style.windowBits > MIN_WINDOW_BITS ? 24 : 16);
    }
    return size;
}

void NLzxDecoder::ReadBlockHeader()
{
    if(this->isOddBlock)
    {
        this->input->Skip(1);
        this->isOddBlock = false;
    }
    this->blockKind = static_cast<NBlockKind>(this->bits.Read(3));
    this->blockLeft = ReadBlockSize();
    switch(this->blockKind)
    {
    case NBlockKind::ALIGNED:
    {
        std::array<quint8, ALIGNED_SYMBOLS> alignedLengths;
        for(quint8& length : alignedLengths)
        {
            length = static_cast<quint8>(this->bits.Read(3));
        }
        this->alignedTable.Build(alignedLengths.data(), alignedLengths.size());
        [[fallthrough]];
    }
    case NBlockKind::VERBATIM:
        ReadLengths(this->mainLengths.data(), BYTE_VALUES);
        ReadLengths(this->mainLengths.data() + BYTE_VALUES, 8 * this->slotCount);
        this->mainTable.Build(this->mainLengths.data(), BYTE_VALUES + 8 * this->slotCount);
        ReadLengths(this->lengthLengths.data(), this->lengthLengths.size());
        this->lengthTable.Build(this->lengthLengths.data(), this->lengthLengths.size());
        break;
    case NBlockKind::UNPACKED:
        // There is always padding, even if the data is already aligned.
        if(this->bits.IsAligned())
        {
            this->bits.Fill();
            this->bits.Drop(NLzxBitReader::WORD_BITS);
        }
        this->bits.AlignToWord();
        for(quint32& offset : this->repeatOffsets)
        {
            offset = this->input->ReadLe32();
        }
        this->isOddBlock = this->blockLeft % 2 != 0;
        break;
    default:
        ThrowDamaged();
    }
}

void NLzxDecoder::CopyUnpacked(size_t size)
{
    this->input->ReadExact(this->window + this->writePos, size);
    this->writePos += size;
}

void NLzxDecoder::DecodeSymbols(size_t size)
{
    const size_t endPos = this->writePos + size;
    while(this->writePos < endPos)
    {
        this->bits.Fill();
        const quint32 symbol = this->mainTable.Decode(this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            continue;
        }

        size_t length = (symbol - BYTE_VALUES) % 8;
        const size_t slot = (symbol - BYTE_VALUES) / 8;
        if(length == LONG_LENGTH)
        {
            length += this->lengthTable.Decode(this->bits);
        }
        length += MIN_MATCH;

        quint32 offset = 0;
        if(slot < REPEAT_COUNT)
        {
            offset = this->repeatOffsets[slot];
            this->repeatOffsets[slot] = this->repeatOffsets[0];
        }
        else
        {
            const unsigned extraBits = GetExtraBits(slot);
            quint32 extra = 0;
            this->bits.Fill();
            if(this->blockKind == NBlockKind::ALIGNED && extraBits >= 3)
            {
                extra = extraBits > 3 ? this->bits.Take(extraBits - 3) << 3 : 0;
                extra |= this->alignedTable.Decode(this->bits);
            }
            else if(extraBits > 0)
            {
                extra = this->bits.Take(extraBits);
            }
            offset = SLOT_BASES[slot] + extra - (REPEAT_COUNT - 1);
            this->repeatOffsets[2] = this->repeatOffsets[1];
            this->repeatOffsets[1] = this->repeatOffsets[0];
        }
        this->repeatOffsets[0] = offset;
        if(length > endPos - this->writePos)
        {
            // Help files fill the last frame with zeros, and a match can go on into them.
            const bool isEnd = size == this->leftSize && size < this->blockLeft && size < this->frameLeft;
            if(!isEnd)
            {
                ThrowDamaged();
            }
            length = endPos - this->writePos;
        }
        CopyMatch(offset, length);
    }
    this->bits.CheckEnd();
}

void NLzxDecoder::Decode()
{
    if(!this->isStarted)
    {
        ReadHeader();
    }
    while(this->writePos < this->writeLimit && !this->isFinished)
    {
        if(this->leftSize == 0)
        {
            this->isFinished = true;
            break;
        }
        while(this->blockLeft == 0)
        {
            ReadBlockHeader();
        }
        const size_t size = static_cast<size_t>(std::min<quint64>({ this->leftSize, this->blockLeft, this->frameLeft }));
        if(this->blockKind == NBlockKind::UNPACKED)
        {
            CopyUnpacked(size);
        }
        else
        {
            DecodeSymbols(size);
        }
        this->leftSize -= size;
        this->blockLeft -= size;
        this->frameLeft -= size;
        if(this->frameLeft == 0)
        {
            this->frameLeft = FRAME_SIZE;
            if(this->blockKind != NBlockKind::UNPACKED && !this->style.isImage)
            {
                this->bits.AlignToWord();
            }
        }
    }
}

}
