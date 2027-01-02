#include "NPalmDocPacker.h"

#include "NMatchFinder.h"

namespace NoAdZip
{

QByteArray NPalmDocPacker::Pack(const QByteArrayView text)
{
    constexpr quint32 MAX_DISTANCE = 2047;
    constexpr quint32 MIN_MATCH = 3;
    constexpr quint32 MAX_MATCH = 10;
    constexpr quint32 DEPTH = 256;
    constexpr quint8 LAST_COUNT = 8; // Bytes up to here say how many bytes follow as they are.
    constexpr quint8 FIRST_HIGH = 0x80;
    constexpr quint8 FIRST_LETTER = 0x40; // letters that can be joined with a space before them
    const std::span<const quint8> data(reinterpret_cast<const quint8*>(text.data()), static_cast<size_t>(text.size()));
    NChainFinder finder(data, { MAX_DISTANCE, DEPTH, MAX_MATCH, MAX_MATCH, true });
    QByteArray packed;
    const auto isPlain = [&data](const size_t pos)
    {
        return data[pos] == 0 || (data[pos] > LAST_COUNT && data[pos] < FIRST_HIGH);
    };
    size_t pos = 0;
    while(pos < data.size())
    {
        NMatch match = finder.Find(pos, MIN_MATCH - 1);
        match.length = std::min(match.length, match.distance); // Some devices cannot read matches that reach into themselves.
        if(match.length >= MIN_MATCH)
        {
            constexpr quint32 LENGTH_BITS = 3;
            constexpr quint32 IS_MATCH = 0x8000;
            const quint32 pair = IS_MATCH | match.distance << LENGTH_BITS | (match.length - MIN_MATCH);
            packed += static_cast<char>(pair >> 8);
            packed += static_cast<char>(pair);
            pos += match.length;
        }
        else if(data[pos] == ' ' && pos + 1 < data.size() && data[pos + 1] >= FIRST_LETTER && data[pos + 1] < FIRST_HIGH)
        {
            packed += static_cast<char>(data[pos + 1] ^ FIRST_HIGH);
            pos += 2;
        }
        else if(isPlain(pos))
        {
            packed += static_cast<char>(data[pos]);
            pos++;
        }
        else
        {
            size_t count = 1;
            while(count < LAST_COUNT && pos + count < data.size() && !isPlain(pos + count))
            {
                count++;
            }
            packed += static_cast<char>(count);
            packed += text.sliced(static_cast<qsizetype>(pos), static_cast<qsizetype>(count));
            pos += count;
        }
    }
    return packed;
}

}
