#include "NLzmaPrices.h"

namespace NoAdZip
{

const NLzmaPrices::NBitPrices NLzmaPrices::BIT_PRICES = MakeBitPrices();

NLzmaPrices::NBitPrices NLzmaPrices::MakeBitPrices()
{
    NBitPrices prices;
    for(size_t index = 0; index < prices.size(); index++)
    {
        const double probability = (static_cast<double>(index) + 0.5) / static_cast<double>(prices.size());
        prices[index] = static_cast<quint8>(std::lround(-std::log2(probability) * ONE_BIT));
    }
    return prices;
}

quint32 NLzmaPrices::GetLiteral(const NProb* probs, quint32 literal)
{
    quint32 price = 0;
    quint32 node = literal | 0x100;
    while(node > 1)
    {
        const quint32 bit = node & 1;
        node >>= 1;
        price += GetBit(probs[node], bit);
    }
    return price;
}

quint32 NLzmaPrices::GetMatchedLiteral(const NProb* probs, quint32 literal, quint32 matchByte)
{
    quint32 price = 0;
    quint32 offset = 0x100;
    quint32 node = 1;
    for(int index = 7; index >= 0; index--)
    {
        matchByte <<= 1;
        const quint32 matchBit = matchByte & offset;
        const quint32 bit = (literal >> index) & 1;
        price += GetBit(probs[offset + matchBit + node], bit);
        node = node * 2 + bit;
        offset &= ~(matchBit ^ (0 - bit));
    }
    return price;
}

template <unsigned BIT_COUNT>
quint32 NLzmaPrices::GetTree(const NProb* probs, quint32 value)
{
    quint32 price = 0;
    quint32 node = value | (1U << BIT_COUNT);
    while(node > 1)
    {
        const quint32 bit = node & 1;
        node >>= 1;
        price += GetBit(probs[node], bit);
    }
    return price;
}

quint32 NLzmaPrices::GetReverseTree(const NProb* probs, unsigned bitCount, quint32 value)
{
    quint32 price = 0;
    quint32 node = 1;
    for(unsigned index = 0; index < bitCount; index++)
    {
        const quint32 bit = (value >> index) & 1;
        price += GetBit(probs[node], bit);
        node = node * 2 + bit;
    }
    return price;
}

void NLzmaPrices::UpdateLengths(const NLzmaModel::NLengthProbs& probs, size_t posStateCount, NLengthTable& table)
{
    constexpr quint32 FIRST_MID = NLzmaModel::MIN_MATCH + 8;
    constexpr quint32 FIRST_HIGH = FIRST_MID + 8;
    const quint32 midPrice = GetBit(probs.isMid, 1);
    const quint32 highPrice = midPrice + GetBit(probs.isHigh, 1);
    for(size_t posState = 0; posState < posStateCount; posState++)
    {
        for(quint32 value = 0; value < 8; value++)
        {
            table[posState][NLzmaModel::MIN_MATCH + value] = GetBit(probs.isMid, 0) + GetTree<3>(probs.low[posState].data(), value);
            table[posState][FIRST_MID + value] = midPrice + GetBit(probs.isHigh, 0) + GetTree<3>(probs.mid[posState].data(), value);
        }
        if(posState == 0)
        {
            for(quint32 length = FIRST_HIGH; length <= NLzmaModel::MAX_MATCH; length++)
            {
                table[0][length] = highPrice + GetTree<8>(probs.high.data(), length - FIRST_HIGH);
            }
        }
        else
        {
            std::copy(table[0].begin() + FIRST_HIGH, table[0].end(), table[posState].begin() + FIRST_HIGH);
        }
    }
}

void NLzmaPrices::Update(const NLzmaModel& model, const NLzmaProps& props)
{
    const NLzmaModel::NProbs& probs = model.probs;
    const size_t posStateCount = size_t{ 1 } << props.posBits;
    UpdateLengths(probs.matchLength, posStateCount, this->matchLengths);
    UpdateLengths(probs.repLength, posStateCount, this->repLengths);

    std::array<quint32, NLzmaModel::FULL_DISTANCE_COUNT> extraPrices{};
    for(quint32 distance = 4; distance < NLzmaModel::FULL_DISTANCE_COUNT; distance++)
    {
        const quint32 slot = GetSlot(distance);
        const unsigned extraBits = (slot >> 1) - 1;
        const quint32 base = (2 | (slot & 1)) << extraBits;
        extraPrices[distance] = GetReverseTree(probs.special.data() + base - slot, extraBits, distance - base);
    }
    for(size_t lengthState = 0; lengthState < NLzmaModel::LENGTH_STATE_COUNT; lengthState++)
    {
        for(quint32 slot = 0; slot < NLzmaModel::SLOT_COUNT; slot++)
        {
            this->slotPrices[lengthState][slot] = GetTree<6>(probs.slot[lengthState].data(), slot);
        }
        for(quint32 distance = 0; distance < NLzmaModel::FULL_DISTANCE_COUNT; distance++)
        {
            this->nearDistances[lengthState][distance] = this->slotPrices[lengthState][GetSlot(distance)] + extraPrices[distance];
        }
        for(quint32 slot = NLzmaModel::FIRST_ALIGN_SLOT; slot < NLzmaModel::SLOT_COUNT; slot++)
        {
            this->slotPrices[lengthState][slot] += ((slot >> 1) - 1 - NLzmaModel::ALIGN_BITS) * ONE_BIT;
        }
    }
    for(quint32 value = 0; value < this->align.size(); value++)
    {
        this->align[value] = GetReverseTree(probs.align.data(), NLzmaModel::ALIGN_BITS, value);
    }
}

}
