#pragma once

#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The four Reduce methods of zip: guesses each byte from the one before it, and repeats earlier data.
class NReduceDecoder final : public NWindowDecoder
{
public:
    // factor: 1 to 4
    NReduceDecoder(NInputPtr input, unsigned factor, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t MAX_FOLLOWERS = 32;

    // The bytes that often come after a certain byte
    struct NFollowers
    {
        std::array<quint8, MAX_FOLLOWERS> bytes{};
        quint8 count = 0;
        quint8 indexBits = 0;
    };

    void ReadFollowers();
    [[nodiscard]] quint8 ReadByte();

    NInputPtr input;
    NLsbBitReader bits;
    unsigned lengthBits;
    quint64 leftSize;
    bool hasFollowers = false;
    quint8 lastByte = 0;
    std::array<NFollowers, 256> followers;
};

}
