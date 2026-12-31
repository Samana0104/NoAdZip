#pragma once

#include <QtTypes>

namespace NoAdZip
{

struct NLzmaProps
{
    quint32 literalContextBits = 3;
    quint32 literalPosBits = 0;
    quint32 posBits = 2;

    // Throws DAMAGED for values that are not allowed.
    [[nodiscard]] static NLzmaProps FromByte(quint8 value);
    [[nodiscard]] quint8 ToByte() const;
};

// The probabilities of LZMA, which decoders and encoders change in the same way
class NLzmaModel final
{
public:
    using NProb = quint16;
    static constexpr unsigned PROB_BITS = 11;
    static constexpr NProb PROB_START = 1U << (PROB_BITS - 1);
    static constexpr unsigned MOVE_BITS = 5; // how fast a probability changes

    static constexpr size_t MIN_MATCH = 2;
    static constexpr size_t MAX_MATCH = 273;
    static constexpr size_t STATE_COUNT = 12;
    static constexpr quint32 LITERAL_STATE_COUNT = 7; // states below this come after a literal
    static constexpr size_t POS_STATE_COUNT = 16;
    static constexpr size_t LENGTH_STATE_COUNT = 4;
    static constexpr size_t SLOT_COUNT = 64;
    static constexpr quint32 FIRST_ALIGN_SLOT = 14; // from here on, only the lowest 4 bits of a distance are modeled
    static constexpr unsigned ALIGN_BITS = 4;
    static constexpr size_t FULL_DISTANCE_COUNT = 128;
    static constexpr size_t LITERAL_PROB_COUNT = 0x300;
    static constexpr size_t REP_COUNT = 4;
    static constexpr quint32 END_MARKER = 0xFFFFFFFF; // as a distance minus 1

    // The next state after a literal
    static constexpr std::array<quint8, STATE_COUNT> LITERAL_NEXT{ 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 4, 5 };

    struct NLengthProbs
    {
        NProb isMid;
        NProb isHigh;
        std::array<std::array<NProb, 8>, POS_STATE_COUNT> low;
        std::array<std::array<NProb, 8>, POS_STATE_COUNT> mid;
        std::array<NProb, 256> high;
    };

    struct NProbs
    {
        std::array<std::array<NProb, POS_STATE_COUNT>, STATE_COUNT> isMatch;
        std::array<NProb, STATE_COUNT> isRep;
        std::array<NProb, STATE_COUNT> isRep0;
        std::array<NProb, STATE_COUNT> isRep1;
        std::array<NProb, STATE_COUNT> isRep2;
        std::array<std::array<NProb, POS_STATE_COUNT>, STATE_COUNT> isRep0Long;
        std::array<std::array<NProb, SLOT_COUNT>, LENGTH_STATE_COUNT> slot;
        std::array<NProb, FULL_DISTANCE_COUNT + 16> special;
        std::array<NProb, 16> align;
        NLengthProbs matchLength;
        NLengthProbs repLength;
    };

    // Call Reset after this.
    void SetProps(const NLzmaProps& props);
    void Reset();

    NProbs probs{};
    std::vector<NProb> literals; // LITERAL_PROB_COUNT for each context
};

}
