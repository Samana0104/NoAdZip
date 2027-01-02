#pragma once

#include "NLzhufTree.h"

namespace NoAdZip
{

// The methods of the Disk Masher System for disks of the Amiga. Each track is packed alone, but can use the window of the last one.
class NMasherDecoder final
{
public:
    struct NTrack
    {
        quint8 method = 0;
        quint8 flags = 0;
        size_t middleSize = 0; // after the first step, before the run lengths
        size_t size = 0;
    };

    NMasherDecoder();

    // Throws DAMAGED, or UNSUPPORTED for an unknown method.
    [[nodiscard]] std::vector<quint8> Unpack(const NTrack& track, const QByteArray& packed);

private:
    static constexpr size_t WINDOW_SIZE = 16384;
    static constexpr size_t CODE_SYMBOLS = 510; // bytes and the match lengths 3 to 256
    static constexpr size_t DISTANCE_SYMBOLS = 20;
    static constexpr unsigned MAX_CODE_BITS = 31;

    // A code with one symbol takes no bits.
    template <size_t SYMBOLS, unsigned BITS>
    struct NCode
    {
        NHuffmanTable<SYMBOLS, BITS, MAX_CODE_BITS> table;
        std::optional<quint32> single = 0;

        void Read(NMsbBitReader& bits, unsigned countBits, unsigned lengthBits);
        [[nodiscard]] quint32 Decode(NMsbBitReader& bits) const;
    };

    void Reset();
    void AddByte(quint8 byte);
    void AddMatch(size_t distance, size_t length);

    void UnpackQuick(NMsbBitReader& bits);
    void UnpackMedium(NMsbBitReader& bits);
    void UnpackDeep(NMsbBitReader& bits);
    void UnpackHeavy(NMsbBitReader& bits, bool hasLargeWindow, bool hasCodes);
    // Distances from 1 to 16384
    [[nodiscard]] size_t ReadDistance(NMsbBitReader& bits) const;
    [[nodiscard]] static std::vector<quint8> UnpackRuns(std::span<const quint8> packed, size_t size);

    std::vector<quint8> window;
    size_t windowMask = 0; // of the current method
    size_t quickPos = 0;
    size_t mediumPos = 0;
    size_t deepPos = 0;
    size_t heavyPos = 0;
    size_t* windowPos = nullptr; // the one of the current method
    size_t lastDistance = 1;
    NLzhufTree::NOffsetTable offsetTable;
    std::optional<NLzhufTree> tree;
    NCode<CODE_SYMBOLS, 12> mainCode;
    NCode<DISTANCE_SYMBOLS, 8> distanceCode;
    std::vector<quint8> out;
    size_t outSize = 0;
};

}
