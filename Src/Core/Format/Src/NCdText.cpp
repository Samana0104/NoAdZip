#include "NCdText.h"

#include "NNameDecoder.h"

namespace NoAdZip
{

QMap<int, QString> NCdText::ReadTitles(const QByteArray& packs, qsizetype packSize)
{
    constexpr qsizetype HEAD_SIZE = 4;
    constexpr qsizetype TEXT_SIZE = 12;
    constexpr quint8 TITLE = 0x80;
    constexpr quint8 BLOCK_MASK = 0x70; // the language
    constexpr quint8 WIDE_FLAG = 0x80;  // letters of two bytes
    constexpr int MAX_TRACK = 99;
    QByteArray joined;
    int track = 0;
    bool isWide = false;
    for(qsizetype pos = 0; pos + HEAD_SIZE + TEXT_SIZE <= packs.size(); pos += packSize)
    {
        const quint8 kind = static_cast<quint8>(packs.at(pos));
        const quint8 detail = static_cast<quint8>(packs.at(pos + 3));
        if(kind != TITLE || (detail & BLOCK_MASK) != 0)
        {
            continue;
        }
        if(joined.isEmpty())
        {
            track = static_cast<quint8>(packs.at(pos + 1)) & 0x7F;
            isWide = (detail & WIDE_FLAG) != 0;
        }
        joined += packs.sliced(pos + HEAD_SIZE, TEXT_SIZE);
    }
    QMap<int, QString> titles;
    QString last;
    qsizetype start = 0;
    const qsizetype width = isWide ? 2 : 1;
    for(qsizetype pos = 0; pos + width <= joined.size() && track <= MAX_TRACK; pos += width)
    {
        if(joined.at(pos) != '\0' || joined.at(pos + width - 1) != '\0')
        {
            continue;
        }
        const QString text = NNameDecoder::Decode(joined.mid(start, pos - start), isWide ? NNameDecoder::JAPANESE : 0).trimmed();
        const bool isRepeated = joined.at(start) == '\t'; // the same as the track before
        last = isRepeated ? last : text;
        if(!last.isEmpty())
        {
            titles.insert(track, last);
        }
        track++;
        start = pos + width;
    }
    return titles;
}

}
