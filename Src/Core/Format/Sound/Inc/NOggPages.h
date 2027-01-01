#pragma once

#include "NByteSink.h"

namespace NoAdZip
{

// Puts the packets of one stream into the pages of an Ogg file.
class NOggPages final
{
public:
    explicit NOggPages(NByteSink& sink);

    // position: what the codec has counted until the end of this packet, mostly samples
    void Add(std::span<const quint8> packet, quint64 position);
    // Starts a new page with the next packet.
    void EndPage();
    // Writes the last page. position: where the sound really ends
    void Finish(quint64 position);

private:
    static constexpr quint64 NO_POSITION = std::numeric_limits<quint64>::max(); // No packet ends in the page.

    void WritePage(bool isLast);

    NByteSink* sink;
    std::vector<quint8> sizes; // of the pieces in the page. A packet ends with the first one that is not full.
    std::vector<quint8> bytes;
    quint64 position = NO_POSITION;
    quint32 number = 0;
    bool isInPacket = false; // The page starts with the rest of a packet.
};

}
