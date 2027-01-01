#pragma once

#include "NBitSpan.h"

namespace NoAdZip
{

// Makes the high tones of HE-AAC. The packets only say how loud they are, and their sound comes from the low tones.
class NBandReplicator final
{
public:
    static constexpr size_t FRAME_SIZE = 1024; // samples before it

    // rate: of the low tones. channelCount: 1 or 2. isDoubled: the rate doubles
    NBandReplicator(quint32 rate, size_t channelCount, bool isDoubled);
    ~NBandReplicator();
    NBandReplicator(const NBandReplicator&) = delete;
    NBandReplicator& operator=(const NBandReplicator&) = delete;

    // Reads what a packet says. end: in bits
    void Read(NBitSpan& bits, size_t end, bool hasChecksum);
    // Changes the sound of the channels. makesStereo: turns one channel into two
    void Process(std::array<std::vector<float>, 2>& sound, bool makesStereo);
    [[nodiscard]] bool HasStereoParts() const;

private:
    class NState;

    std::unique_ptr<NState> state;
};

}
