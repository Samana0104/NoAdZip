#include "NCdText.h"

#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 TITLE_KIND = 0x80;
constexpr quint8 ARTIST_KIND = 0x81;
constexpr quint8 INFO_KIND = 0x8F;
constexpr qsizetype TEXT_IN_PACK = 12;

struct NPackHead
{
    quint8 kind = 0;
    quint8 track = 0;
    qsizetype letters = 0; // of the same text that are in the packs before
};

void AddPack(QByteArray& packs, const NPackHead& head, const QByteArray& text)
{
    constexpr quint16 POLYNOMIAL = 0x1021;
    constexpr quint16 HIGHEST = 0x8000;
    constexpr qsizetype MAX_LETTERS = 15;
    QByteArray pack;
    pack += static_cast<char>(head.kind);
    pack += static_cast<char>(head.track);
    pack += static_cast<char>(packs.size() / NCdText::PACK_SIZE);
    pack += static_cast<char>(std::min(head.letters, MAX_LETTERS));
    pack += text.leftJustified(TEXT_IN_PACK, '\0', true);
    quint16 sum = 0;
    for(const char value : pack)
    {
        sum ^= static_cast<quint16>(static_cast<quint8>(value) << 8);
        for(int bit = 0; bit < 8; bit++)
        {
            sum = static_cast<quint16>(sum << 1 ^ ((sum & HIGHEST) != 0 ? POLYNOMIAL : 0));
        }
    }
    sum = static_cast<quint16>(~sum);
    pack += static_cast<char>(sum >> 8);
    pack += static_cast<char>(sum & 0xFF);
    packs += pack;
}

// All texts of one kind follow each other, with a zero at the end of each.
void AddTexts(QByteArray& packs, quint8 kind, const QList<QByteArray>& texts)
{
    QByteArray data;
    NPackHead head{ kind, 0, 0 };
    for(qsizetype track = 0; track < texts.size(); track++)
    {
        const QByteArray text = texts.at(track) + '\0';
        for(qsizetype index = 0; index < text.size(); index++)
        {
            if(data.isEmpty())
            {
                head = { kind, static_cast<quint8>(track), index };
            }
            data += text.at(index);
            if(data.size() == TEXT_IN_PACK)
            {
                AddPack(packs, head, data);
                data.clear();
            }
        }
    }
    if(!data.isEmpty())
    {
        AddPack(packs, head, data);
    }
}

}

QByteArray NCdText::Make(const std::vector<NText>& texts)
{
    constexpr qsizetype INFO_COUNT = 3;
    constexpr qsizetype MAX_PACKS = 256 - INFO_COUNT;
    constexpr quint8 ENGLISH = 9;
    const bool isLatin = std::ranges::all_of(texts, [](const NText& text)
                                             {
                                                 return QString::fromLatin1(text.title.toLatin1()) == text.title && QString::fromLatin1(text.artist.toLatin1()) == text.artist;
                                             });
    QByteArray packs;
    std::array<quint8, 2> counts{};
    // There is not much room, so long texts get shorter until all of them fit.
    for(qsizetype maxSize = 160; maxSize > 0; maxSize = maxSize * 3 / 4)
    {
        const auto encode = [isLatin, maxSize](const QString& text)
        {
            QString shorter = text.left(maxSize);
            shorter.remove(QChar(u'\0'));
            const QByteArray encoded = isLatin ? shorter.toLatin1() : shorter.toUtf8();
            return encoded;
        };
        QList<QByteArray> titles;
        QList<QByteArray> artists;
        for(const NText& text : texts)
        {
            titles.push_back(encode(text.title));
            artists.push_back(encode(text.artist));
        }
        packs.clear();
        AddTexts(packs, TITLE_KIND, titles);
        counts[0] = static_cast<quint8>(packs.size() / PACK_SIZE);
        const bool hasArtists = std::ranges::any_of(artists, [](const QByteArray& artist)
                                                    {
                                                        return !artist.isEmpty();
                                                    });
        if(hasArtists)
        {
            AddTexts(packs, ARTIST_KIND, artists);
        }
        counts[1] = static_cast<quint8>(packs.size() / PACK_SIZE - counts[0]);
        if(packs.size() / PACK_SIZE <= MAX_PACKS)
        {
            break;
        }
    }
    constexpr qsizetype COUNTS_START = 4;
    constexpr qsizetype LAST_START = 20;
    constexpr qsizetype LANGUAGE_START = 28;
    QByteArray info(INFO_COUNT * TEXT_IN_PACK, '\0');
    info[1] = 1; // the first track
    info[2] = static_cast<char>(texts.size() - 1);
    info[COUNTS_START] = static_cast<char>(counts[0]);
    info[COUNTS_START + 1] = static_cast<char>(counts[1]);
    info[COUNTS_START + (INFO_KIND - TITLE_KIND)] = INFO_COUNT;
    info[LAST_START] = static_cast<char>(packs.size() / PACK_SIZE + INFO_COUNT - 1);
    info[LANGUAGE_START] = ENGLISH;
    for(qsizetype index = 0; index < INFO_COUNT; index++)
    {
        AddPack(packs, { INFO_KIND, static_cast<quint8>(index), 0 }, info.sliced(index * TEXT_IN_PACK, TEXT_IN_PACK));
    }
    return packs;
}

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
