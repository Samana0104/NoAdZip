#pragma once

#include "NLzmaPrices.h"
#include "NMatchFinder.h"
#include "NPackLevel.h"
#include "NPackMonitor.h"
#include "NRangeEncoder.h"

namespace NoAdZip
{

// Compresses a block of data with LZMA. The result does not depend on earlier data.
class NLzmaPacker final
{
public:
    struct NSettings
    {
        NLzmaProps props;
        quint32 dictionarySize = 0;
        size_t blockSize = 0;   // how much data to pack at once
        quint32 niceLength = 0; // matches this long are used without looking further
        quint32 depth = 0;
        bool isFast = false; // takes the first good match instead of comparing prices
    };

    [[nodiscard]] static NSettings GetSettings(NPackLevel level);
    // Memory for packing one block
    [[nodiscard]] static quint64 GetMemory(const NSettings& settings);

    // monitor may be nullptr.
    NLzmaPacker(std::span<const quint8> data, const NSettings& settings, const NPackMonitor* monitor = nullptr);

    // LZMA2 chunks that start with a new dictionary, without the end mark
    [[nodiscard]] std::vector<quint8> PackLzma2();
    // hasEnd: with an end marker. Without it, the decoder has to know the size.
    [[nodiscard]] std::vector<quint8> PackLzma(bool hasEnd = true);

private:
    using NReps = std::array<quint32, NLzmaModel::REP_COUNT>;

    // A literal if distance is 0. Length 1 with a distance repeats one byte.
    struct NStep
    {
        quint32 length;
        quint32 distance;
    };
    // The cheapest way to a position
    struct NNode
    {
        quint32 price;
        quint32 previous;   // the node where the way comes from
        NStep first;        // length 0 if there is only the tail
        quint32 tailLength; // then a literal, and this many bytes from the same distance again
        quint32 state;
        NReps reps;
    };

    void ResetState();
    void ReportProgress();

    // These add steps for the next part of the data.
    void Parse();
    void ParseFast();
    // Not inline, because there are not enough registers for more than this.
    [[gnu::noinline]] [[nodiscard]] NMatch FindRow(size_t position);
    void ParseByPrice();

    // Finds the matches at the next position, up to the maximum length.
    void FindMatches();
    void SkipMatches(size_t count);
    [[nodiscard]] quint32 GetRepLength(size_t pos, quint32 distance, quint32 limit) const;
    // Fills in state and distances of a node, which depend on the way to it.
    void EnterNode(size_t index);
    void TryStep(size_t index, quint32 price, size_t previous, const NStep& first, quint32 tailLength);
    // Tries a literal after a step, then the same distance again.
    void TryTail(size_t index, size_t stepEnd, quint32 price, quint32 state, const NStep& first, quint32 distance);
    [[nodiscard]] const NLzmaModel::NProb* GetLiteralProbs(size_t pos) const;
    [[nodiscard]] quint32 GetLiteralPrice(size_t pos, quint32 state, quint32 distance) const;
    [[nodiscard]] quint32 GetRepPrice(size_t rep, quint32 length, quint32 state, size_t posState) const;

    [[nodiscard]] static quint32 GetNextState(quint32 state, const NStep& step, bool isRep);

    void Encode(const NStep& step);
    void EncodeLiteral();
    void EncodeMatch(quint32 distance, quint32 length);
    void EncodeLength(NLzmaModel::NLengthProbs& probs, quint32 length, size_t posState);

    std::span<const quint8> data;
    NSettings settings;
    size_t posMask;
    size_t literalPosMask;

    std::optional<NTreeFinder> treeFinder;
    std::optional<NRowFinder> rowFinder;
    std::array<NMatch, NLzmaModel::MAX_MATCH + 1> matches;
    size_t matchCount = 0;
    bool hasMatches = false; // the matches for parsePos are known already
    size_t parsePos = 0;     // the steps lead to this position
    std::vector<NStep> steps;
    size_t nextStep = 0;
    const NPackMonitor* monitor;
    size_t reportedPos = 0;
    std::vector<NNode> nodes;
    size_t lastNode = 0;
    NLzmaPrices prices;
    int leftUntilUpdate = 0;

    NLzmaModel model;
    NRangeEncoder range;
    size_t pos = 0; // encoded up to here
    quint32 state = 0;
    NReps reps{}; // the last distances, minus 1
};

}
