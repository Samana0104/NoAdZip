#include "NWordHuffman.h"

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

// The last code of a length, with ones behind it
quint32 FillCode(const quint32 code, const quint32 length)
{
    constexpr quint32 CODE_BITS = 32;
    const quint32 filled = length == 0 ? 0 : static_cast<quint32>(((quint64{ code } + 1) << (CODE_BITS - length)) - 1);
    return filled;
}

}

NWordHuffman::NWordHuffman(const QByteArray& codes)
{
    constexpr quint64 TABLES_POS = 8;
    constexpr quint32 LENGTH_MASK = 0x1F;
    constexpr quint32 IS_COMPLETE = 0x80;
    constexpr quint32 CODE_SHIFT = 8;
    if(!codes.startsWith("HUFF"))
    {
        ThrowDamaged();
    }
    NByteParser parser(codes);
    parser.Seek(TABLES_POS);
    const quint32 fastPos = parser.ReadBe32();
    const quint32 rangePos = parser.ReadBe32();
    parser.Seek(fastPos);
    for(NFastCode& code : this->fastCodes)
    {
        const quint32 value = parser.ReadBe32();
        code.length = static_cast<quint8>(value & LENGTH_MASK);
        code.isComplete = (value & IS_COMPLETE) != 0;
        code.last = FillCode(value >> CODE_SHIFT, code.length);
        if(code.length == 0)
        {
            ThrowDamaged();
        }
    }
    parser.Seek(rangePos);
    for(quint32 length = 1; length <= MAX_LENGTH; length++)
    {
        this->firstCodes[length] = static_cast<quint32>(quint64{ parser.ReadBe32() } << (MAX_LENGTH - length));
        this->lastCodes[length] = FillCode(parser.ReadBe32(), length);
    }
}

void NWordHuffman::AddPhrases(const QByteArray& record)
{
    constexpr quint64 COUNT_POS = 8;
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint32 MAX_BITS = 16;
    constexpr quint16 IS_PLAIN = 0x8000;
    if(!record.startsWith("CDIC"))
    {
        ThrowDamaged();
    }
    NByteParser parser(record);
    parser.Seek(COUNT_POS);
    const quint32 total = parser.ReadBe32();
    const quint32 bits = parser.ReadBe32();
    if(bits > MAX_BITS || total < this->phrases.size())
    {
        ThrowDamaged();
    }
    const quint64 count = std::min<quint64>(quint64{ 1 } << bits, total - this->phrases.size());
    for(quint64 index = 0; index < count; index++)
    {
        parser.Seek(HEADER_SIZE + index * sizeof(quint16));
        parser.Seek(HEADER_SIZE + parser.ReadBe16());
        const quint16 size = parser.ReadBe16();
        NPhrase phrase;
        phrase.text = parser.ReadBytes(size & ~IS_PLAIN);
        phrase.isPacked = (size & IS_PLAIN) == 0;
        this->phrases.push_back(std::move(phrase));
    }
}

QByteArray NWordHuffman::Unpack(const QByteArrayView packed, const qsizetype maxSize)
{
    QByteArray text;
    UnpackTo(text, packed, maxSize, 0);
    return text;
}

void NWordHuffman::UnpackTo(QByteArray& text, const QByteArrayView packed, const qsizetype maxSize, const int depth)
{
    constexpr int MAX_DEPTH = 32;
    constexpr qsizetype CODE_BITS = 32;
    constexpr quint32 FAST_SHIFT = 24;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    quint64 window = 0;
    qsizetype windowBits = 0;
    qsizetype pos = 0;
    qsizetype left = packed.size() * 8;
    while(left > 0)
    {
        while(windowBits < CODE_BITS) // with zeros after the end
        {
            window = window << 8 | (pos < packed.size() ? static_cast<quint8>(packed[pos]) : 0);
            pos++;
            windowBits += 8;
        }
        const quint32 code = static_cast<quint32>(window >> (windowBits - CODE_BITS));
        const NFastCode& fast = this->fastCodes[code >> FAST_SHIFT];
        quint32 length = fast.length;
        quint32 last = fast.last;
        if(!fast.isComplete)
        {
            while(length < MAX_LENGTH && code < this->firstCodes[length])
            {
                length++;
            }
            last = this->lastCodes[length];
        }
        left -= length;
        windowBits -= length;
        if(left < 0) // only the bits that fill the last byte
        {
            break;
        }
        const quint32 number = (last - code) >> (MAX_LENGTH - length);
        if(last < code || number >= this->phrases.size())
        {
            ThrowDamaged();
        }
        NPhrase& phrase = this->phrases[number];
        if(phrase.isPacked)
        {
            if(phrase.isBusy)
            {
                ThrowDamaged();
            }
            phrase.isBusy = true;
            QByteArray plain;
            UnpackTo(plain, phrase.text, maxSize, depth + 1);
            phrase.text = plain;
            phrase.isPacked = false;
            phrase.isBusy = false;
        }
        if(phrase.text.size() > maxSize - text.size())
        {
            ThrowDamaged();
        }
        text += phrase.text;
    }
}

}
