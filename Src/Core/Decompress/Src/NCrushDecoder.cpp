#include "NCrushDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 END_CODE = 256;
constexpr size_t FIRST_CODE = 257;
constexpr unsigned MAX_CODE_BITS = 13;
constexpr size_t STRING_MODE_COUNT = 375;
constexpr quint8 USAGE_USED = 4;
constexpr quint8 USAGE_NEW = 2;

}

NCrushDecoder::NCrushDecoder(NInputPtr input)
    : NWindowDecoder(0, MAX_CODES + 1)
    , input(std::move(input))
    , bits(*this->input)
    , codeCount(FIRST_CODE)
    , searchPos(FIRST_CODE)
{
    for(size_t code = 0; code < FIRST_CODE; code++)
    {
        this->strings[code].last = static_cast<quint8>(code);
        this->usage[code] = USAGE_USED;
    }
}

quint32 NCrushDecoder::ReadCode()
{
    quint32 code = 0;
    this->bits.Fill();
    if(!this->isByteMode)
    {
        code = this->bits.Take(this->codeBits);
        code = code < BYTE_VALUES ? code ^ 0xFF : code;
    }
    else if(this->bits.Take(1) != 0)
    {
        code = this->bits.Take(this->codeBits) + BYTE_VALUES;
    }
    else
    {
        code = this->bits.Take(8);
    }
    return code;
}

void NCrushDecoder::SetNextGrowth()
{
    this->nextGrowth = (size_t{ 1 } << this->codeBits);
    if(!this->isByteMode)
    {
        this->nextGrowth -= std::min<size_t>(this->nextGrowth, BYTE_VALUES);
    }
}

void NCrushDecoder::UpdateMode(bool isString)
{
    this->stringCount -= this->history[this->historyPos] ? 1 : 0;
    this->stringCount += isString ? 1 : 0;
    this->history[this->historyPos] = isString;
    this->historyPos = (this->historyPos + 1) % HISTORY;
    const bool isNewByteMode = this->stringCount < STRING_MODE_COUNT;
    if(isNewByteMode != this->isByteMode)
    {
        this->isByteMode = isNewByteMode;
        SetNextGrowth();
    }
}

void NCrushDecoder::UpdateCodeBits()
{
    if(this->codeCount - FIRST_CODE >= this->nextGrowth && this->codeBits < MAX_CODE_BITS)
    {
        this->codeBits++;
        SetNextGrowth();
    }
}

void NCrushDecoder::MarkUsed(quint32 code)
{
    size_t length = 0;
    while(code != NO_CODE)
    {
        this->usage[code] = USAGE_USED;
        code = this->strings[code].parent;
        length++;
        if(length > MAX_CODES)
        {
            ThrowDamaged();
        }
    }
}

quint8 NCrushDecoder::WriteString(quint32 code)
{
    quint8* const start = this->window + this->writePos;
    quint8* out = start;
    // MarkUsed has already checked that the string ends.
    while(code != NO_CODE)
    {
        *out++ = this->strings[code].last;
        code = this->strings[code].parent;
    }
    std::reverse(start, out);
    this->writePos += static_cast<size_t>(out - start);
    return *start;
}

void NCrushDecoder::AddString(quint32 parent, quint8 last)
{
    size_t place = this->codeCount;
    if(this->codeCount < MAX_CODES)
    {
        this->codeCount++;
    }
    else
    {
        // Every string that the search passes gets older. It ends at the first one that is no longer used.
        quint8 smallest = std::numeric_limits<quint8>::max();
        size_t index = this->searchPos;
        bool isSearching = true;
        while(isSearching)
        {
            index = index + 1 < MAX_CODES ? index + 1 : FIRST_CODE;
            quint8& use = this->usage[index];
            if(use < smallest)
            {
                place = index;
                smallest = use;
            }
            use -= use > 0 ? 1 : 0;
            isSearching = use != 0 && index != this->searchPos;
        }
        this->searchPos = index;
    }
    this->strings[place] = { parent, last };
    this->usage[place] = USAGE_NEW;
}

void NCrushDecoder::Decode()
{
    this->bits.CheckEnd();
    while(this->writePos < this->writeLimit)
    {
        const quint32 code = ReadCode();
        if(code == END_CODE)
        {
            this->isFinished = true;
            break;
        }
        // The code after the last one stands for the previous string and its first byte.
        const bool isNewCode = code == this->codeCount;
        const quint32 known = isNewCode ? this->previous : code;
        if(code > this->codeCount || code >= MAX_CODES || known == NO_CODE)
        {
            ThrowDamaged();
        }
        MarkUsed(known);
        UpdateMode(code >= BYTE_VALUES);
        const quint8 first = WriteString(known);
        if(isNewCode)
        {
            this->window[this->writePos++] = first;
        }
        if(this->previous != NO_CODE)
        {
            AddString(this->previous, first);
        }
        this->previous = code;
        UpdateCodeBits();
    }
}

}
