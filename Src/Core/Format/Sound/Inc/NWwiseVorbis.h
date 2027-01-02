#pragma once

#include "NVorbisHeads.h"
#include "NVorbisSetup.h"

namespace NoAdZip
{

// The Vorbis of Wwise, a tool for sound in games. Its packets leave out everything that always stays the same, and the codes come from
// a list that is not in the file. This puts the usual packets together again, without unpacking the sound.
class NWwiseVorbis final
{
public:
    struct NOptions
    {
        NVorbisHeads::NOptions head;
        bool isCut = false; // The packets with sound have a shorter start.
    };

    // setup: the packet in front of the sound. Throws DAMAGED.
    NWwiseVorbis(const NOptions& options, std::span<const quint8> setup);

    // The three packets that an Ogg file starts with
    [[nodiscard]] const std::vector<std::vector<quint8>>& GetHeads() const;
    [[nodiscard]] const std::shared_ptr<const NVorbisSetup>& GetSetup() const;
    // The size of the block in a packet. start: its first byte
    [[nodiscard]] size_t GetBlockSize(quint8 start) const;
    // The usual form of a packet with sound. isLastLong, isNextLong: the blocks next to it
    [[nodiscard]] std::vector<quint8> MakePacket(std::span<const quint8> packet, bool isLastLong, bool isNextLong) const;
    [[nodiscard]] bool IsLong(quint8 start) const;

private:
    NOptions options;
    std::vector<std::vector<quint8>> heads;
    std::shared_ptr<const NVorbisSetup> setup;
};

}
