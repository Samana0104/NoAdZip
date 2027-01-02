#pragma once

#include "NFileReader.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// The kinds of packets in a message of OpenPGP that matter here
enum class NPgpKind : quint8
{
    PUBLIC_KEY_SESSION = 1,
    SIGNATURE = 2,
    PASSWORD_SESSION = 3,
    SIGNATURE_START = 4,
    COMPRESSED = 8,
    ENCRYPTED = 9,
    MARKER = 10,
    LITERAL = 11,
    SIGNED_ENCRYPTED = 18,
    SEALED_ENCRYPTED = 20, // only GnuPG writes this
    PADDING = 21
};

// A packet in a file
struct NPgpPacket
{
    NPgpKind kind{};
    std::vector<NExtent> body; // Long packets are written in parts.
};

// Reads the packets of OpenPGP (RFC 4880, RFC 9580).
class NPgpPackets final
{
public:
    NPgpPackets() = delete;

    // Reads the next packet and moves pos behind it. Throws DAMAGED if this is not one.
    // maxParts: With fewer parts than there are, the body is only the start, and pos is somewhere in it.
    [[nodiscard]] static NPgpPacket Next(const NFileReader& file, quint64& pos, size_t maxParts = std::numeric_limits<size_t>::max());

    // The body of the next packet in a stream. The rest of it has to be read before the next one starts.
    class NBody final : public NByteSource
    {
    public:
        explicit NBody(NInputPtr input);

        [[nodiscard]] size_t Read(quint8* out, size_t size) override;
        [[nodiscard]] NPgpKind GetKind() const;
        // Unknown if the packet is written in parts
        [[nodiscard]] std::optional<quint64> GetSize() const;

    private:
        NInputPtr input;
        NPgpKind kind{};
        quint64 left = 0;
        bool isEndless = false; // until the end of the stream
        bool hasMore = false;   // another part follows
        bool hasParts = false;
    };
};

}
