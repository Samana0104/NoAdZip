#pragma once

#include "NLsbBitWriter.h"
#include "NVorbisLines.h"

namespace NoAdZip
{

// How our files of Vorbis are stored: their books, and everything else that stands in front of the sound
class NVorbisBooks final
{
public:
    static constexpr size_t SHORT_COUNT = 8; // short blocks that stand in for a long one

    // The codes for several numbers at once
    struct NBook
    {
        size_t size = 1; // numbers in a code
        int highest = 0; // they go from -highest to highest, or from 0 if the book is for counts
        int step = 1;    // that they are multiplied with
        bool isCount = false;
        std::vector<quint8> lengths;
        std::vector<quint32> codes; // with the first bit at the bottom

        [[nodiscard]] size_t GetEntry(const int* numbers) const;
        void Write(NLsbBitWriter& out, size_t entry) const;
    };
    // A way to store a part of the spectrum: the books for one pass after another, the one with the largest step first
    struct NKind
    {
        int highest = 0;
        quint32 bits = 0; // about how many its own name takes
        std::vector<size_t> books;
    };
    // The sizes for short and for long blocks
    struct NSize
    {
        size_t blockSize = 0;
        size_t partSize = 0; // values that share a kind
        NVorbisLines lines;  // the points of the curves
    };

    static constexpr size_t KIND_BOOK = 0;  // two kinds in a code
    static constexpr size_t POINT_BOOK = 1; // the numbers of the points
    static constexpr int HEIGHT_STEP = 2;
    static constexpr int TOLERANCE = 2; // Points that are closer to their lines than that are left out.

    NVorbisBooks(quint32 rate, unsigned channels);

    [[nodiscard]] const NSize& GetSize(bool isLong) const;
    [[nodiscard]] const NBook& GetBook(size_t index) const;
    [[nodiscard]] static const std::vector<NKind>& GetKinds();
    // Channels that are stored as a size and the difference
    [[nodiscard]] const std::vector<std::pair<size_t, size_t>>& GetPairs() const;
    // The number for a kind of packet. mixed: a bit for each pair that is really stored like that
    [[nodiscard]] static size_t GetMode(bool isLong, size_t mixed);
    [[nodiscard]] size_t GetModeCount() const;
    [[nodiscard]] unsigned GetModeBits() const;

    // The first and the last of the three packets in front of the sound
    [[nodiscard]] std::vector<quint8> MakeHead(quint32 bitrate) const;
    [[nodiscard]] std::vector<quint8> MakeSetup() const;

private:
    void WriteFloor(NLsbBitWriter& out, const NSize& size) const;
    static void WriteResidue(NLsbBitWriter& out, const NSize& size);

    quint32 rate;
    unsigned channels;
    std::vector<std::pair<size_t, size_t>> pairs;
    std::vector<NSize> sizes; // short and long
};

}
