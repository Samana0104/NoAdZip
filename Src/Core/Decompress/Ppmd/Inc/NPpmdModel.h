#pragma once

#include "NArchiveError.h"
#include "NPpmdAllocator.h"

namespace NoAdZip
{

// What both PPMd variants have in common. TContext is the layout of a context, TModel the class of the variant.
template <typename TModel, typename TContext>
class NPpmdModel : public NPpmdAllocator
{
public:
    static constexpr int END_MARK = -1; // the escape from the lowest context, which ends the data

    // Returns the next byte or END_MARK. Throws DAMAGED for data that no encoder writes.
    template <typename TRange>
    [[nodiscard]] int DecodeSymbol(TRange& range)
    {
        TModel& model = static_cast<TModel&>(*this);
        // 0xFF for symbols that can still appear. The lower contexts do not repeat the symbols of the higher ones.
        std::array<quint8, 256> mask;
        if(this->minContext->GetCount() != 1)
        {
            NPpmdState* state = GetStates(this->minContext);
            const quint32 total = this->minContext->totalFreq;
            const quint32 count = range.GetThreshold(total);
            quint32 high = state->freq;
            if(count < high)
            {
                range.Decode(0, high);
                this->foundState = state;
                const int symbol = state->symbol;
                model.UpdateFirst();
                return symbol;
            }
            this->previousSuccess = 0;
            const NPpmdState* const last = state + this->minContext->GetCount() - 1;
            while(state != last)
            {
                state++;
                high += state->freq;
                if(high > count)
                {
                    range.Decode(high - state->freq, state->freq);
                    this->foundState = state;
                    const int symbol = state->symbol;
                    model.UpdateOther();
                    return symbol;
                }
            }
            if(count >= total)
            {
                ThrowDamaged();
            }
            model.OnEscape();
            range.Decode(high, total - high);
            mask.fill(0xFF);
            for(const NPpmdState* seen = GetStates(this->minContext); seen <= last; seen++)
            {
                mask[seen->symbol] = 0;
            }
        }
        else
        {
            quint16& prob = model.GetBinaryProb();
            NPpmdState* const state = this->minContext->GetOnlyState();
            const quint32 mean = (prob + (1U << (PERIOD_BITS - 2))) >> PERIOD_BITS;
            if(!range.DecodeBit(prob, BINARY_BITS))
            {
                prob = static_cast<quint16>(prob + (1U << INTERVAL_BITS) - mean);
                this->foundState = state;
                const int symbol = state->symbol;
                model.UpdateBinary();
                return symbol;
            }
            prob = static_cast<quint16>(prob - mean);
            this->initialEscape = ESCAPE_START[prob >> 10];
            mask.fill(0xFF);
            mask[state->symbol] = 0;
            this->previousSuccess = 0;
        }

        while(true)
        {
            const quint32 maskedCount = this->minContext->GetCount();
            do
            {
                this->orderFall++;
                if(this->minContext->suffix == 0)
                {
                    return END_MARK;
                }
                this->minContext = At<TContext>(this->minContext->suffix);
            } while(this->minContext->GetCount() == maskedCount);

            std::array<NPpmdState*, 256> candidates;
            const quint32 candidateCount = this->minContext->GetCount() - maskedCount;
            quint32 found = 0;
            quint32 high = 0;
            for(NPpmdState* state = GetStates(this->minContext); found != candidateCount; state++)
            {
                const quint8 stateMask = mask[state->symbol];
                high += state->freq & stateMask;
                candidates[found] = state;
                found += stateMask & 1;
            }

            quint32 escapeFreq = 0;
            NPpmdSee& see = model.GetEscape(maskedCount, escapeFreq);
            const quint32 total = escapeFreq + high;
            const quint32 count = range.GetThreshold(total);
            if(count < high)
            {
                size_t index = 0;
                quint32 sum = candidates[0]->freq;
                while(sum <= count)
                {
                    index++;
                    sum += candidates[index]->freq;
                }
                NPpmdState* const state = candidates[index];
                range.Decode(sum - state->freq, state->freq);
                see.Update();
                this->foundState = state;
                const int symbol = state->symbol;
                model.UpdateAfterEscape();
                return symbol;
            }
            if(count >= total)
            {
                ThrowDamaged();
            }
            range.Decode(high, total - high);
            see.sum = static_cast<quint16>(see.sum + total);
            for(quint32 index = 0; index < candidateCount; index++)
            {
                mask[candidates[index]->symbol] = 0;
            }
        }
    }

protected:
    static constexpr quint32 MAX_FREQ = 124;
    static constexpr unsigned INTERVAL_BITS = 7;
    static constexpr unsigned PERIOD_BITS = NPpmdSee::PERIOD_BITS;
    static constexpr unsigned BINARY_BITS = INTERVAL_BITS + PERIOD_BITS;
    static constexpr quint8 HIGH_SYMBOL = 0x40; // text below this is digits and punctuation
    static constexpr std::array<quint8, 16> ESCAPE_START{ 25, 14, 9, 7, 5, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2 };
    static constexpr std::array<quint16, 8> BINARY_START{ 0x3CDD, 0x1F3F, 0x59BF, 0x48F3, 0x64A1, 0x5ABC, 0x6632, 0x6051 };

    NPpmdModel()
    {
        this->countToBinary.fill(6);
        std::fill_n(this->countToBinary.begin(), 11, quint8{ 4 });
        this->countToBinary[0] = 0;
        this->countToBinary[1] = 2;
    }

    [[nodiscard]] NPpmdState* GetStates(const TContext* context) const
    {
        return At<NPpmdState>(context->states);
    }

    [[nodiscard]] static NPpmdState* FindState(NPpmdState* state, quint8 symbol)
    {
        while(state->symbol != symbol)
        {
            state++;
        }
        return state;
    }

    // Starts with one context that knows every byte.
    void StartModel(quint32 order)
    {
        ResetHeap();
        this->maxOrder = order;
        this->orderFall = order;
        this->initialRun = -static_cast<qint32>(std::min(order, 12U)) - 1;
        this->runLength = this->initialRun;
        this->previousSuccess = 0;

        this->highUnit -= UNIT_SIZE;
        this->minContext = reinterpret_cast<TContext*>(this->highUnit);
        this->maxContext = this->minContext;
        this->foundState = reinterpret_cast<NPpmdState*>(this->lowUnit);
        this->lowUnit += 256 / 2 * UNIT_SIZE;
        *this->minContext = TContext{};
        this->minContext->SetCount(256);
        this->minContext->totalFreq = 256 + 1;
        this->minContext->states = OffsetOf(this->foundState);
        for(quint32 symbol = 0; symbol < 256; symbol++)
        {
            this->foundState[symbol] = { static_cast<quint8>(symbol), 1, { 0, 0 } };
        }
    }

    // Halves the frequencies of a context when one gets too large, and drops the symbols that reach 0.
    // Returns the frequency left for escapes. The caller handles a context with only one symbol left.
    quint32 HalveFreqs(quint32& sum, quint32& droppedCount)
    {
        NPpmdState* const states = GetStates(this->minContext);
        NPpmdState* state = this->foundState;
        std::rotate(states, state, state + 1);
        state = states;
        quint32 escapeFreq = this->minContext->totalFreq - state->freq;
        const quint32 adder = this->orderFall != 0 ? 1 : 0;
        state->freq = static_cast<quint8>((state->freq + 4 + adder) >> 1);
        sum = state->freq;
        const quint32 count = this->minContext->GetCount();
        for(quint32 index = 1; index < count; index++)
        {
            state++;
            escapeFreq -= state->freq;
            state->freq = static_cast<quint8>((state->freq + adder) >> 1);
            sum += state->freq;
            if(state[0].freq > state[-1].freq)
            {
                const NPpmdState moved = *state;
                NPpmdState* place = state;
                do
                {
                    place[0] = place[-1];
                    place--;
                } while(place != states && moved.freq > place[-1].freq);
                *place = moved;
            }
        }
        droppedCount = 0;
        while(state->freq == 0)
        {
            droppedCount++;
            state--;
        }
        return escapeFreq + droppedCount;
    }

    TContext* minContext = nullptr;
    TContext* maxContext = nullptr;
    NPpmdState* foundState = nullptr;
    quint32 orderFall = 0;
    quint32 initialEscape = 0;
    quint32 previousSuccess = 0;
    quint32 maxOrder = 0;
    qint32 runLength = 0;
    qint32 initialRun = 0;
    std::array<quint8, 256> countToBinary{}; // number of symbols - 1 → index into the binary contexts
    NPpmdSee fixedSee;                       // for contexts that know every byte
};

}
