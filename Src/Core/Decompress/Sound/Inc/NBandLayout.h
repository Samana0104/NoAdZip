#pragma once

#include "NBitSpan.h"

namespace NoAdZip
{

// Says which bands hold the high tones of HE-AAC, and where they are copied from
struct NBandLayout
{
    static constexpr size_t MAX_COUNT = 48; // of all high bands
    static constexpr size_t MAX_NOISE_PARTS = 5;
    static constexpr size_t MAX_PATCHES = 5;

    // What a packet says about it
    struct NHead
    {
        // The edges are made from these.
        struct NEdges
        {
            quint8 start = 0;
            quint8 stop = 0;
            quint8 skipped = 0;
            quint8 scale = 2;
            bool isWarped = true;
            quint8 noiseBands = 2;

            [[nodiscard]] bool operator==(const NEdges& other) const = default;
        };

        bool isCoarse = false;
        NEdges edges;
        quint8 limitBands = 2;
        quint8 limit = 2;
        bool isSmooth = false;   // the loudness moves slowly from step to step
        bool isBandWise = false; // all tones of a band get the same change

        void Read(NBitSpan& bits);
    };
    struct NPatch
    {
        size_t start = 0;
        size_t count = 0;
    };

    NBandLayout() = default;
    // rate: after the high tones are added. Throws DAMAGED.
    NBandLayout(const NHead& head, quint32 rate);

    // isFine: one of the two widths of the parts
    [[nodiscard]] const std::vector<size_t>& GetParts(bool isFine) const;

    size_t start = 0; // the first high band
    size_t count = 0;
    std::vector<size_t> fine; // edges of the parts
    std::vector<size_t> rough;
    std::vector<size_t> noise;
    std::vector<size_t> limits; // starts with 0 for the first high band
    std::vector<NPatch> patches;

private:
    void SetMain(const NHead::NEdges& edges, quint32 rate);
    void SetPatches(quint32 rate);
    void SetLimits(quint8 limitBands);

    size_t lowest = 0;
    size_t highest = 0;
    std::vector<size_t> main; // all edges that the others are taken from
};

}
