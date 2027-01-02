#include "NFseEncoder.h"

namespace NoAdZip
{

NFseEncoder::NShares NFseEncoder::MakeShares(std::span<const quint32> counts, quint32 total, unsigned bits)
{
    const quint32 size = 1U << bits;
    NShares shares{};
    qint32 left = static_cast<qint32>(size);
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        if(counts[symbol] > 0)
        {
            const quint32 share = static_cast<quint32>((static_cast<quint64>(counts[symbol]) * size + total / 2) / total);
            shares[symbol] = static_cast<qint16>(std::max(share, 1U));
            left -= shares[symbol];
        }
    }
    // Give or take single states where it changes the size of the result the least.
    while(left != 0)
    {
        const int change = left > 0 ? 1 : -1;
        size_t best = 0;
        double bestGain = -std::numeric_limits<double>::infinity();
        for(size_t symbol = 0; symbol < counts.size(); symbol++)
        {
            if(counts[symbol] == 0 || shares[symbol] + change < 1)
            {
                continue;
            }
            // About counts * log2((share + change) / share), up to a constant factor
            const double gain = change * static_cast<double>(counts[symbol]) / (shares[symbol] + change * 0.5);
            if(gain > bestGain)
            {
                bestGain = gain;
                best = symbol;
            }
        }
        shares[best] = static_cast<qint16>(shares[best] + change);
        left -= change;
    }
    return shares;
}

unsigned NFseEncoder::ChooseBits(std::span<const quint32> counts, quint32 total, unsigned maxBits)
{
    const size_t usedCount = counts.size() - static_cast<size_t>(std::count(counts.begin(), counts.end(), 0U));
    // A large table does not pay off for few symbols, but every symbol needs a state.
    const unsigned wantedBits = static_cast<unsigned>(std::bit_width(total - 1));
    unsigned bits = std::min(maxBits, wantedBits > 2 ? wantedBits - 2 : 0);
    bits = std::max(bits, static_cast<unsigned>(std::bit_width(usedCount)) + 1);
    bits = std::clamp(bits, MIN_BITS, maxBits);
    return bits;
}

void NFseEncoder::WriteShares(const NShares& shares, unsigned bits, std::vector<quint8>& out)
{
    constexpr quint32 REPEAT_ZERO = 3; // three more symbols without a share
    NLsbBitWriter writer;
    writer.Write(bits - MIN_BITS, 4);

    // The numbers get shorter as fewer states are left.
    quint32 left = (1U << bits) + 1;
    quint32 threshold = 1U << bits;
    unsigned bitCount = bits + 1;
    size_t symbol = 0;
    bool isAfterZero = false;
    while(left > 1)
    {
        if(isAfterZero)
        {
            size_t zeroCount = 0;
            while(shares[symbol + zeroCount] == 0)
            {
                zeroCount++;
            }
            symbol += zeroCount;
            for(; zeroCount >= REPEAT_ZERO; zeroCount -= REPEAT_ZERO)
            {
                writer.Write(REPEAT_ZERO, 2);
            }
            writer.Write(static_cast<quint32>(zeroCount), 2);
        }
        const int share = shares[symbol++];
        const quint32 shortCount = 2 * threshold - 1 - left; // this many values need one bit less
        left -= static_cast<quint32>(std::abs(share));
        quint32 value = static_cast<quint32>(share + 1);
        isAfterZero = share == 0;
        if(value >= threshold)
        {
            value += shortCount;
        }
        writer.Write(value, value < shortCount ? bitCount - 1 : bitCount);
        while(left < threshold)
        {
            bitCount--;
            threshold >>= 1;
        }
    }
    writer.Align();
    out.insert(out.end(), writer.GetBytes().begin(), writer.GetBytes().end());
}

void NFseEncoder::Build(const NShares& newShares, size_t newSymbolCount, unsigned newBits)
{
    this->shares = newShares;
    this->symbolCount = newSymbolCount;
    this->bits = newBits;
    this->isValid = true;
    const quint32 size = 1U << newBits;

    // Spread the symbols over the states in the same way as the decoder.
    std::array<quint8, size_t{ 1 } << MAX_BITS> stateSymbols{};
    std::array<quint32, MAX_SYMBOLS + 1> firstStates{};
    size_t highest = size;
    for(size_t symbol = 0; symbol < newSymbolCount; symbol++)
    {
        firstStates[symbol + 1] = firstStates[symbol] + static_cast<quint32>(std::abs(newShares[symbol]));
        if(newShares[symbol] == -1)
        {
            highest--;
            stateSymbols[highest] = static_cast<quint8>(symbol);
        }
    }
    const size_t step = (size >> 1) + (size >> 3) + 3;
    size_t position = 0;
    for(size_t symbol = 0; symbol < newSymbolCount; symbol++)
    {
        for(qint16 index = 0; index < newShares[symbol]; index++)
        {
            stateSymbols[position] = static_cast<quint8>(symbol);
            do
            {
                position = (position + step) & (size - 1);
            } while(position >= highest);
        }
    }

    for(size_t symbol = 0; symbol < newSymbolCount; symbol++)
    {
        const quint32 share = static_cast<quint32>(std::abs(newShares[symbol]));
        if(share == 0)
        {
            continue;
        }
        const quint32 maxBits = share == 1 ? newBits : newBits + 1 - static_cast<unsigned>(std::bit_width(share - 1));
        const quint32 minState = share == 1 ? size : share << maxBits;
        this->symbols[symbol] = { (maxBits << 16) - minState, static_cast<qint32>(firstStates[symbol]) - static_cast<qint32>(share) };
    }
    for(quint32 state = 0; state < size; state++)
    {
        this->states[firstStates[stateSymbols[state]]++] = static_cast<quint16>(size + state);
    }
}

void NFseEncoder::BuildSingle(quint8 symbol)
{
    this->shares.fill(0);
    this->shares[symbol] = 1;
    this->symbolCount = size_t{ symbol } + 1;
    this->bits = 0;
    this->isValid = true;
    this->symbols[symbol] = { 0, 0 };
    this->states[0] = 1; // for Start
    this->states[1] = 1; // for Encode, which goes from state 1 to state 1
}

double NFseEncoder::GetCost(std::span<const quint32> counts) const
{
    double cost = 0;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        if(counts[symbol] == 0)
        {
            continue;
        }
        if(symbol >= this->symbolCount || this->shares[symbol] == 0)
        {
            return std::numeric_limits<double>::infinity();
        }
        cost += counts[symbol] * (this->bits - std::log2(static_cast<double>(std::abs(this->shares[symbol]))));
    }
    return cost;
}

}
