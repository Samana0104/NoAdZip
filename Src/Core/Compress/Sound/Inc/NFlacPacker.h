#pragma once

#include "NPackLevel.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound into the frames of FLAC. Each frame can be packed on its own, so several threads can use one packer.
class NFlacPacker final
{
public:
    static constexpr size_t BLOCK_SIZE = 4096; // samples of each channel in a frame

    // Only whole bytes for a sample, and up to 8 channels
    NFlacPacker(const NSoundFormat& format, NPackLevel level);

    // samples: one block, or less at the end of the sound. number: of the frame
    [[nodiscard]] std::vector<quint8> Pack(std::span<const qint32> samples, quint64 number) const;

private:
    struct NWindow
    {
        size_t start = 0;
        std::vector<double> values;
    };
    struct NChannelPlan;

    [[nodiscard]] std::vector<NWindow> MakeWindows(size_t size) const;
    [[nodiscard]] NChannelPlan Plan(std::vector<qint32> samples, unsigned bits, std::span<const NWindow> windows) const;

    NSoundFormat format;
    size_t maxOrder = 0;          // of the linear prediction
    size_t pieceCount = 1;        // parts of a block that get a prediction of their own
    unsigned partitionBits = 0;   // at most this often, the numbers are cut in half to describe their size
    std::vector<NWindow> windows; // for a full block
};

}
