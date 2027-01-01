#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The packets of an Ogg file. Each page holds packets, or parts of them, of one stream.
class NOggFile final
{
public:
    static constexpr quint64 UNKNOWN = std::numeric_limits<quint64>::max();

    // Radio stations and some albums put one stream behind another.
    struct NStream
    {
        // Where a page ends. It says what the codec has counted until there, mostly samples.
        struct NMark
        {
            size_t packetEnd = 0; // behind the last packet that is complete
            quint64 position = UNKNOWN;
        };

        quint32 number = 0;
        std::vector<NExtent> pieces;               // of the packets
        std::vector<quint32> ends;                 // of each packet in the list of pieces
        std::vector<std::array<quint8, 2>> starts; // the first bytes of each packet
        std::vector<NMark> marks;
        bool isUsed = true;

        [[nodiscard]] size_t GetCount() const;
        [[nodiscard]] QByteArray ReadPacket(const NFileReader& file, size_t index) const;
        // The bytes of all packets from this one on, one behind another
        [[nodiscard]] std::vector<NExtent> GetPieces(size_t firstPacket) const;
        [[nodiscard]] quint64 GetEnd() const; // the last known position, or 0
    };
    // Gets the first packet of a stream, and returns false if nobody needs the rest. Then only the next packet is kept.
    using NCanUse = std::function<bool(const QByteArray& packet)>;

    NOggFile() = delete;

    [[nodiscard]] static std::vector<NStream> Read(const NFileReader& file, const NCanUse& canUse);
};

}
