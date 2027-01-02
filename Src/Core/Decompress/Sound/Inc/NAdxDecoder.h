#pragma once

#include "NPacketDecoder.h"

namespace NoAdZip
{

// ADX, the older codec in games with tools from CRI. Each sample is guessed from the two before it, and 4 bits hold the difference.
class NAdxDecoder final : public NPacketDecoder
{
public:
    enum class NKind : quint8
    {
        FIXED = 2, // one of four guesses for each block
        USUAL = 3,
        POWERS = 4 // The size of the steps is a power of two.
    };
    struct NOptions
    {
        NKind kind = NKind::USUAL;
        unsigned channels = 1;
        quint32 rate = 0;
        quint16 cutoff = 0;  // the frequency that the guess is made for
        size_t partSize = 0; // of a block, for one channel
        bool isOld = false;  // rounds the two parts of the guess on their own
    };
    // How much of the last two samples goes into a guess
    using NGuess = std::pair<int, int>;

    static constexpr size_t HEAD_SIZE = 2; // of a part
    static constexpr unsigned GUESS_BITS = 12;

    explicit NAdxDecoder(const NOptions& options);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

    [[nodiscard]] static NGuess MakeGuess(quint16 cutoff, quint32 rate);
    // The samples in a block
    [[nodiscard]] static quint32 GetCount(size_t partSize);

private:
    NOptions options;
    NGuess guess;
    std::vector<std::pair<int, int>> last; // the two last samples of each channel
};

}
