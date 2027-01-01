#pragma once

#include "NVorbisFloor.h"

namespace NoAdZip
{

// What a decoder of Vorbis has to know before the first packet with sound
struct NVorbisSetup
{
    // How the values below the curve are stored
    struct NResidue
    {
        static constexpr size_t PASS_COUNT = 8;

        struct NKind
        {
            std::array<std::optional<size_t>, PASS_COUNT> books; // for each pass over the spectrum
        };

        quint32 kind = 0; // 1 and 2 keep the values of a part together. 2 also mixes the channels.
        size_t start = 0;
        size_t end = 0;
        size_t partSize = 0;
        size_t kindBook = 0;
        std::vector<NKind> kinds;
    };
    // How the channels of a packet are stored
    struct NMapping
    {
        struct NPart
        {
            size_t floor = 0;
            size_t residue = 0;
        };

        std::vector<std::pair<size_t, size_t>> pairs; // channels that are stored as a size and the difference
        std::vector<size_t> channelParts;
        std::vector<NPart> parts;
    };
    struct NMode
    {
        bool isLong = false;
        size_t mapping = 0;
    };

    static constexpr quint8 SETUP_MARK = 5;
    static constexpr size_t MARK_SIZE = 7;

    unsigned channels = 0;
    quint32 rate = 0;
    std::array<size_t, 2> blockSizes{}; // short and long
    std::vector<NVorbisBook> books;
    std::vector<NVorbisFloorPtr> floors;
    std::vector<NResidue> residues;
    std::vector<NMapping> mappings;
    std::vector<NMode> modes;

    // head and setup: the first and the third packet. Throws DAMAGED, or UNSUPPORTED.
    [[nodiscard]] static std::shared_ptr<const NVorbisSetup> Read(std::span<const quint8> head, std::span<const quint8> setup);

    // The size of the block in a packet, or nothing if it has no sound. start: the first byte
    [[nodiscard]] std::optional<size_t> GetBlockSize(quint8 start) const;
    [[nodiscard]] unsigned GetModeBits() const;

private:
    void ReadHead(NVorbisBits& bits);
    [[nodiscard]] NResidue ReadResidue(NVorbisBits& bits) const;
    [[nodiscard]] NMapping ReadMapping(NVorbisBits& bits) const;
};

}
