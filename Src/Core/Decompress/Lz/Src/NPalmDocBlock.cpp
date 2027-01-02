#include "NPalmDocBlock.h"

#include "NArchiveError.h"

namespace NoAdZip
{

QByteArray NPalmDocBlock::Unpack(const QByteArrayView packed, const qsizetype maxSize)
{
    constexpr quint8 LAST_COUNT = 8;     // 1 to 8: so many bytes follow as they are
    constexpr quint8 FIRST_MATCH = 0x80; // two bytes with a distance and a length
    constexpr quint8 FIRST_SPACE = 0xC0; // a space and a letter
    constexpr quint32 DISTANCE_BITS = 11;
    constexpr quint32 LENGTH_BITS = 3;
    constexpr quint32 MIN_MATCH = 3;
    QByteArray text;
    text.reserve(maxSize);
    for(qsizetype pos = 0; pos < packed.size();)
    {
        const quint8 code = static_cast<quint8>(packed[pos]);
        pos++;
        if(code >= FIRST_SPACE)
        {
            text += ' ';
            text += static_cast<char>(code ^ FIRST_MATCH);
        }
        else if(code >= FIRST_MATCH)
        {
            if(pos == packed.size())
            {
                ThrowDamaged();
            }
            const quint32 pair = (static_cast<quint32>(code) << 8 | static_cast<quint8>(packed[pos])) & ((1U << (DISTANCE_BITS + LENGTH_BITS)) - 1);
            pos++;
            const qsizetype distance = pair >> LENGTH_BITS;
            const quint32 length = (pair & ((1U << LENGTH_BITS) - 1)) + MIN_MATCH;
            if(distance == 0 || distance > text.size())
            {
                ThrowDamaged();
            }
            for(quint32 index = 0; index < length; index++)
            {
                text += text[text.size() - distance];
            }
        }
        else if(code >= 1 && code <= LAST_COUNT)
        {
            if(code > packed.size() - pos)
            {
                ThrowDamaged();
            }
            text += packed.sliced(pos, code);
            pos += code;
        }
        else
        {
            text += static_cast<char>(code);
        }
        if(text.size() > maxSize)
        {
            ThrowDamaged();
        }
    }
    return text;
}

}
