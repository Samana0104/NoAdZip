#pragma once

#include "NLzmaModel.h"

namespace NoAdZip
{

// How many bits the encoder would need for each choice, in 1/16 bits
class NLzmaPrices final
{
public:
    using NProb = NLzmaModel::NProb;
    static constexpr quint32 MAX_PRICE = 1U << 30;

    // Prices of lengths and distances are kept in tables. Call this again from time to time.
    void Update(const NLzmaModel& model, const NLzmaProps& props);

    [[gnu::always_inline]] [[nodiscard]] static inline quint32 GetBit(NProb prob, quint32 bit)
    {
        return BIT_PRICES[(prob ^ (((1U << NLzmaModel::PROB_BITS) - 1) & (0 - bit))) >> PROB_SHIFT];
    }

    [[nodiscard]] static quint32 GetLiteral(const NProb* probs, quint32 literal);
    // After a match, when the byte at the last distance is known to be wrong
    [[nodiscard]] static quint32 GetMatchedLiteral(const NProb* probs, quint32 literal, quint32 matchByte);

    [[nodiscard]] quint32 GetMatchLength(quint32 length, size_t posState) const
    {
        return this->matchLengths[posState][length];
    }

    [[nodiscard]] quint32 GetRepLength(quint32 length, size_t posState) const
    {
        return this->repLengths[posState][length];
    }

    // distance: minus 1
    [[nodiscard]] inline quint32 GetDistance(quint32 distance, quint32 length) const
    {
        const size_t lengthState = std::min<size_t>(length - NLzmaModel::MIN_MATCH, NLzmaModel::LENGTH_STATE_COUNT - 1);
        quint32 price = 0;
        if(distance < NLzmaModel::FULL_DISTANCE_COUNT)
        {
            price = this->nearDistances[lengthState][distance];
        }
        else
        {
            price = this->slotPrices[lengthState][GetSlot(distance)] + this->align[distance & 0xF];
        }
        return price;
    }

    // The number that stands for the highest bits of a distance
    [[gnu::always_inline]] [[nodiscard]] static inline quint32 GetSlot(quint32 distance)
    {
        quint32 slot = distance;
        if(distance >= 4)
        {
            const quint32 topBit = static_cast<quint32>(std::bit_width(distance)) - 1;
            slot = topBit * 2 + ((distance >> (topBit - 1)) & 1);
        }
        return slot;
    }

private:
    static constexpr unsigned PROB_SHIFT = 4;
    static constexpr quint32 ONE_BIT = 16;
    static constexpr size_t BIT_PRICE_COUNT = 1U << (NLzmaModel::PROB_BITS - PROB_SHIFT);
    using NBitPrices = std::array<quint8, BIT_PRICE_COUNT>;
    using NLengthTable = std::array<std::array<quint32, NLzmaModel::MAX_MATCH + 1>, NLzmaModel::POS_STATE_COUNT>;

    [[nodiscard]] static NBitPrices MakeBitPrices();
    static void UpdateLengths(const NLzmaModel::NLengthProbs& probs, size_t posStateCount, NLengthTable& table);
    template <unsigned BIT_COUNT>
    [[nodiscard]] static quint32 GetTree(const NProb* probs, quint32 value);
    [[nodiscard]] static quint32 GetReverseTree(const NProb* probs, unsigned bitCount, quint32 value);

    static const NBitPrices BIT_PRICES;

    NLengthTable matchLengths;
    NLengthTable repLengths;
    std::array<std::array<quint32, NLzmaModel::SLOT_COUNT>, NLzmaModel::LENGTH_STATE_COUNT> slotPrices;
    std::array<std::array<quint32, NLzmaModel::FULL_DISTANCE_COUNT>, NLzmaModel::LENGTH_STATE_COUNT> nearDistances;
    std::array<quint32, 16> align;
};

}
