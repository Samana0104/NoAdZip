#pragma once

#include "NBandFilter.h"
#include "NBandTables.h"

namespace NoAdZip
{

// Makes two channels from one. The packets only say where the parts of the sound are between the speakers, and how alike both channels are.
class NStereoParts final
{
public:
    static constexpr size_t STEP_COUNT = NBandFilter::STEP_COUNT;
    static constexpr size_t NEXT_COUNT = 6; // steps of the lowest bands from the next packet
    static constexpr size_t INPUT_COUNT = STEP_COUNT + NEXT_COUNT;

    using NComplex = NBandFilter::NComplex;
    using NInput = std::array<std::array<NComplex, NBandFilter::BAND_COUNT>, INPUT_COUNT>;
    using NOutput = NBandFilter::NBands;

    NStereoParts();

    // Reads what a packet says. end: in bits. Throws DAMAGED.
    void Read(NBitSpan& bits, size_t end);
    void Process(const NInput& bands, NOutput& left, NOutput& right);

private:
    static constexpr size_t MAX_PARTS = 34;  // that have their own numbers
    static constexpr size_t MAX_TURNED = 17; // parts whose channels are turned against each other
    static constexpr size_t MAX_BANDS = 91;  // after the lowest ones are split further
    static constexpr size_t MAX_LOW = 5;     // bands that are split
    static constexpr size_t LOW_SIZE = INPUT_COUNT + NEXT_COUNT;
    static constexpr size_t LINK_COUNT = 3; // filters in a row that make the other sound
    static constexpr size_t MAX_DELAY = 14;
    static constexpr size_t LINK_DELAY = 5; // the longest one of them

    using NNumbers = std::array<int, MAX_PARTS>;
    using NRow = std::array<NComplex, STEP_COUNT>;

    // The numbers for some steps
    struct NSpan
    {
        size_t end = 0; // step
        NNumbers places{};
        NNumbers likeness{};
        NNumbers turns{};
        NNumbers wholeTurns{};
    };
    // How much of the sound, and of the other sound, goes to each channel
    struct NMix
    {
        std::array<NComplex, 2> sound;
        std::array<NComplex, 2> other;
    };
    // The turns of a part in the two spans before, the newest one first
    struct NTurns
    {
        std::array<NComplex, 2> whole{ 1, 1 };
        std::array<NComplex, 2> between{ 1, 1 };
    };
    struct NBandKind;
    struct NSplit;

    [[nodiscard]] static const NSplit& GetSplit(bool isFine);
    // before: the same numbers of the steps before
    [[nodiscard]] static NNumbers ReadNumbers(NBitSpan& bits, NBandTables::NKind kind, size_t count, const NNumbers& before, int lowest, int highest);
    void SplitLow(const NInput& bands, const NSplit& split);
    void MakeOther(const NSplit& split);
    void SetFine(bool isNowFine);
    [[nodiscard]] std::array<NMix, MAX_PARTS> GetMixes(const NSpan& span, const NSplit& split);

    // Of the head
    bool hasPlaces = false;
    bool hasLikeness = false;
    bool hasMore = false;
    quint8 placeMode = 0;
    quint8 likenessMode = 0;
    bool hasTurns = false;

    std::vector<NSpan> spans;
    NSpan last;
    bool isFine = false; // 34 parts instead of 20

    std::array<std::array<NComplex, LOW_SIZE>, MAX_LOW> low{}; // input of the filters that split the lowest bands
    std::vector<NRow> sound;                                   // by band
    std::vector<NRow> other;
    std::vector<std::array<NComplex, MAX_DELAY + STEP_COUNT>> delayed;
    std::vector<std::array<std::array<NComplex, LINK_DELAY + STEP_COUNT>, LINK_COUNT>> links;
    // The loudness of each part, to find sudden sounds
    std::array<float, MAX_PARTS> peaks{};
    std::array<float, MAX_PARTS> powers{};
    std::array<float, MAX_PARTS> falls{};
    std::array<NMix, MAX_PARTS> lastMixes{};
    std::array<NTurns, MAX_TURNED> lastTurns{};
};

}
