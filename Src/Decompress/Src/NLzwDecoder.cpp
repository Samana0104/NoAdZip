#include "NLzwDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 CLEAR_CODE = 256;
constexpr quint32 END_CODE = 257;
constexpr quint32 LITERAL_COUNT = 256;
constexpr unsigned GROUP_SIZE = 8;

}

NLzwStyle NLzwStyle::FromCompress(quint8 settings)
{
    constexpr quint8 BITS_MASK = 0x1F;
    constexpr quint8 CLEAR_FLAG = 0x80;
    NLzwStyle style;
    style.maxBits = settings & BITS_MASK;
    style.hasClearCode = (settings & CLEAR_FLAG) != 0;
    return style;
}

NLzwDecoder::NLzwDecoder(NInputPtr input, const NLzwStyle& style)
    : NWindowDecoder(0, MAX_CODES)
    , input(std::move(input))
    , style(style)
    , prefixes(MAX_CODES)
    , suffixes(MAX_CODES)
    , lengths(MAX_CODES, 1)
{
    if(this->style.maxBits < MIN_BITS || this->style.maxBits > MAX_BITS)
    {
        ThrowDamaged();
    }
    for(quint32 code = 0; code < LITERAL_COUNT; code++)
    {
        this->suffixes[code] = static_cast<quint8>(code);
    }
    this->firstCode = LITERAL_COUNT + (style.hasClearCode ? 1 : 0) + (style.hasEndCode ? 1 : 0);
    this->nextCode = this->firstCode;
}

bool NLzwDecoder::ReadCode(quint32& code)
{
    while(this->bitCount < this->codeBits)
    {
        if(this->input->IsAtEnd())
        {
            return false;
        }
        this->bits |= static_cast<quint64>(*this->input->pos++) << this->bitCount;
        this->bitCount += 8;
    }
    code = static_cast<quint32>(this->bits) & ((1U << this->codeBits) - 1);
    this->bits >>= this->codeBits;
    this->bitCount -= this->codeBits;
    this->groupPos = (this->groupPos + 1) % GROUP_SIZE;
    return true;
}

// When the code size changes, the rest of the group is unused.
void NLzwDecoder::SkipGroup()
{
    quint32 unused = 0;
    while(this->style.hasGroups && this->groupPos != 0 && ReadCode(unused))
    {
    }
}

void NLzwDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        // Codes get longer when the table is full.
        if(this->nextCode >= (1U << this->codeBits) && this->codeBits < this->style.maxBits)
        {
            SkipGroup();
            this->codeBits++;
        }
        quint32 code = 0;
        if(!ReadCode(code))
        {
            this->isFinished = true;
            return;
        }
        if(code == CLEAR_CODE && this->style.hasClearCode)
        {
            SkipGroup();
            this->codeBits = MIN_BITS;
            this->nextCode = this->firstCode;
            this->previousCode = -1;
            continue;
        }
        if(code == END_CODE && this->style.hasEndCode)
        {
            this->isFinished = true;
            return;
        }
        // The code after the last one stands for the previous string and its first byte.
        const bool isNewCode = code == this->nextCode && this->previousCode >= 0;
        if((code >= this->nextCode && !isNewCode) || (this->previousCode < 0 && code >= LITERAL_COUNT))
        {
            ThrowDamaged();
        }

        quint32 current = isNewCode ? static_cast<quint32>(this->previousCode) : code;
        const size_t length = this->lengths[current];
        quint8* const out = this->window + this->writePos;
        for(size_t index = length; index > 0; index--)
        {
            out[index - 1] = this->suffixes[current];
            current = this->prefixes[current];
        }
        this->firstByte = out[0];
        this->writePos += length;
        if(isNewCode)
        {
            out[length] = this->firstByte;
            this->writePos++;
        }

        if(this->previousCode >= 0 && this->nextCode < (1U << this->style.maxBits))
        {
            this->prefixes[this->nextCode] = static_cast<quint16>(this->previousCode);
            this->suffixes[this->nextCode] = this->firstByte;
            this->lengths[this->nextCode] = this->lengths[static_cast<quint32>(this->previousCode)] + 1;
            this->nextCode++;
        }
        this->previousCode = static_cast<qint32>(code);
    }
}

}
