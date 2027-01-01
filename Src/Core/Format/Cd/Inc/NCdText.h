#pragma once

#include <QByteArray>
#include <QMap>

namespace NoAdZip
{

// The names that the start of a music CD can hold, next to its table of contents
class NCdText final
{
public:
    static constexpr qsizetype PACK_SIZE = 18; // with a checksum of 2 bytes, which some programs leave out

    static constexpr qsizetype SHORT_PACK_SIZE = 16;

    NCdText() = delete;

    struct NText
    {
        QString title;
        QString artist;
    };
    // Makes packs of PACK_SIZE. texts: of the album, and then of all tracks
    [[nodiscard]] static QByteArray Make(const std::vector<NText>& texts);

    // Returns the titles by the number of the track. 0 is the album. Damaged packs are left out.
    // packSize: 16 or 18
    [[nodiscard]] static QMap<int, QString> ReadTitles(const QByteArray& packs, qsizetype packSize = PACK_SIZE);
};

}
