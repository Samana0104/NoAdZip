#include "NPpmd7Model.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 GetHighFlag(quint8 symbol)
{
    return symbol >= 0x40 ? 8 : 0;
}

}

NPpmd7Model::NPpmd7Model()
{
    quint8 value = 0;
    quint32 left = 1;
    for(size_t count = 0; count < this->countToSee.size(); count++)
    {
        this->countToSee[count] = value;
        left--;
        if(left == 0)
        {
            value++;
            left = value > 2 ? value - 2U : 1U;
        }
    }
}

void NPpmd7Model::Start(quint32 order, quint32 memorySize)
{
    Allocate(memorySize);
    this->maxOrder = order;
    Restart();
}

bool NPpmd7Model::IsStarted() const
{
    return this->minContext != nullptr;
}

void NPpmd7Model::Restart()
{
    StartModel(this->maxOrder);
    for(size_t freq = 0; freq < this->binaryProbs.size(); freq++)
    {
        for(size_t index = 0; index < this->binaryProbs[freq].size(); index++)
        {
            this->binaryProbs[freq][index] = static_cast<quint16>((1U << BINARY_BITS) - BINARY_START[index % 8] / (freq + 2));
        }
    }
    for(size_t row = 0; row < this->sees.size(); row++)
    {
        NPpmdSee see;
        see.shift = PERIOD_BITS - 4;
        see.sum = static_cast<quint16>((5 * row + 10) << see.shift);
        see.count = 4;
        this->sees[row].fill(see);
    }
}

void NPpmd7Model::GlueFreeBlocks()
{
    // While joining, free blocks form a list in both directions, so that a joined block can be taken out.
    struct NNode
    {
        quint16 stamp; // 0 for free blocks. Used memory never has 0 here.
        quint16 unitCount;
        quint32 next;
        quint32 previous;
    };
    static_assert(sizeof(NNode) == UNIT_SIZE);

    this->glueCount = 255;
    const quint32 head = this->startOffset + this->size;
    quint32 current = head;
    for(quint32 index = 0; index < INDEX_COUNT; index++)
    {
        quint32 next = this->freeLists[index];
        this->freeLists[index] = 0;
        this->freeCounts[index] = 0;
        while(next != 0)
        {
            NNode* const node = At<NNode>(next);
            const quint32 following = At<NFreeNode>(next)->next;
            node->next = current;
            At<NNode>(current)->previous = next;
            current = next;
            node->stamp = 0;
            node->unitCount = this->indexToUnits[index];
            next = following;
        }
    }
    At<NNode>(head)->stamp = 1;
    At<NNode>(head)->next = current;
    At<NNode>(current)->previous = head;
    if(this->lowUnit != this->highUnit)
    {
        reinterpret_cast<NNode*>(this->lowUnit)->stamp = 1;
    }

    while(current != head)
    {
        NNode* const node = At<NNode>(current);
        quint32 unitCount = node->unitCount;
        while(true)
        {
            const NNode* const neighbor = node + unitCount;
            unitCount += neighbor->unitCount;
            if(neighbor->stamp != 0 || unitCount >= 0x10000)
            {
                break;
            }
            At<NNode>(neighbor->previous)->next = neighbor->next;
            At<NNode>(neighbor->next)->previous = neighbor->previous;
            node->unitCount = static_cast<quint16>(unitCount);
        }
        current = node->next;
    }

    current = At<NNode>(head)->next;
    while(current != head)
    {
        const NNode* const node = At<NNode>(current);
        const quint32 next = node->next;
        InsertBlock(At<NFreeNode>(current), node->unitCount);
        current = next;
    }
}

NPpmd7Context* NPpmd7Model::CreateSuccessors(bool skipsFirst)
{
    NPpmd7Context* context = this->minContext;
    const quint32 upBranch = this->foundState->GetSuccessor();
    const quint8 foundSymbol = this->foundState->symbol;
    std::array<NPpmdState*, MAX_ORDER> pending;
    size_t pendingCount = 0;
    if(!skipsFirst)
    {
        pending[pendingCount++] = this->foundState;
    }
    while(context->suffix != 0)
    {
        context = At<NPpmd7Context>(context->suffix);
        NPpmdState* const state = context->count != 1 ? FindState(GetStates(context), foundSymbol) : context->GetOnlyState();
        const quint32 successor = state->GetSuccessor();
        if(successor != upBranch)
        {
            context = At<NPpmd7Context>(successor);
            if(pendingCount == 0)
            {
                return context;
            }
            break;
        }
        pending[pendingCount++] = state;
    }

    NPpmdState newState;
    newState.symbol = *At<quint8>(upBranch);
    newState.SetSuccessor(upBranch + 1);
    if(context->count == 1)
    {
        newState.freq = context->GetOnlyState()->freq;
    }
    else
    {
        const quint32 freq = FindState(GetStates(context), newState.symbol)->freq - 1U;
        const quint32 rest = context->totalFreq - context->count - freq;
        newState.freq = static_cast<quint8>(1 + (2 * freq <= rest ? (5 * freq > rest ? 1 : 0) : (2 * freq + 3 * rest - 1) / (2 * rest)));
    }

    while(pendingCount > 0)
    {
        NPpmd7Context* const child = static_cast<NPpmd7Context*>(AllocateContext());
        if(!child)
        {
            return nullptr;
        }
        child->count = 1;
        *child->GetOnlyState() = newState;
        child->suffix = OffsetOf(context);
        pendingCount--;
        pending[pendingCount]->SetSuccessor(OffsetOf(child));
        context = child;
    }
    return context;
}

void NPpmd7Model::UpdateModel()
{
    const quint8 foundSymbol = this->foundState->symbol;
    const quint32 foundFreq = this->foundState->freq;
    quint32 foundSuccessor = this->foundState->GetSuccessor();

    if(foundFreq < MAX_FREQ / 4 && this->minContext->suffix != 0)
    {
        NPpmd7Context* const context = At<NPpmd7Context>(this->minContext->suffix);
        if(context->count == 1)
        {
            NPpmdState* const state = context->GetOnlyState();
            if(state->freq < 32)
            {
                state->freq++;
            }
        }
        else
        {
            NPpmdState* const states = GetStates(context);
            NPpmdState* state = FindState(states, foundSymbol);
            if(state != states && state[0].freq >= state[-1].freq)
            {
                std::swap(state[0], state[-1]);
                state--;
            }
            if(state->freq < MAX_FREQ - 9)
            {
                state->freq += 2;
                context->totalFreq += 2;
            }
        }
    }

    if(this->orderFall == 0)
    {
        NPpmd7Context* const context = CreateSuccessors(true);
        if(!context)
        {
            Restart();
            return;
        }
        this->minContext = context;
        this->maxContext = context;
        this->foundState->SetSuccessor(OffsetOf(context));
        return;
    }

    *this->text++ = foundSymbol;
    quint32 successor = OffsetOf(this->text);
    if(this->text >= this->unitsStart)
    {
        Restart();
        return;
    }
    if(foundSuccessor != 0)
    {
        if(foundSuccessor <= successor)
        {
            const NPpmd7Context* const context = CreateSuccessors(false);
            if(!context)
            {
                Restart();
                return;
            }
            foundSuccessor = OffsetOf(context);
        }
        this->orderFall--;
        if(this->orderFall == 0)
        {
            successor = foundSuccessor;
            this->text -= this->maxContext != this->minContext ? 1 : 0;
        }
    }
    else
    {
        this->foundState->SetSuccessor(successor);
        foundSuccessor = OffsetOf(this->minContext);
    }

    const quint32 minCount = this->minContext->count;
    const quint32 rest = this->minContext->totalFreq - minCount - (foundFreq - 1);
    for(NPpmd7Context* context = this->maxContext; context != this->minContext; context = At<NPpmd7Context>(context->suffix))
    {
        const quint32 count = context->count;
        if(count != 1)
        {
            if((count & 1) == 0)
            {
                // The block is full.
                const quint32 oldUnits = count >> 1;
                const quint32 index = ToIndex(oldUnits);
                if(index != ToIndex(oldUnits + 1))
                {
                    void* const larger = AllocateUnits(index + 1);
                    if(!larger)
                    {
                        Restart();
                        return;
                    }
                    void* const old = GetStates(context);
                    std::memcpy(larger, old, size_t{ oldUnits } * UNIT_SIZE);
                    InsertNode(old, index);
                    context->states = OffsetOf(larger);
                }
            }
            const quint32 total = context->totalFreq;
            context->totalFreq = static_cast<quint16>(total + (2 * count < minCount ? 1 : 0) + (4 * count <= minCount && total <= 8 * count ? 2 : 0));
        }
        else
        {
            NPpmdState* const state = static_cast<NPpmdState*>(AllocateUnits(0));
            if(!state)
            {
                Restart();
                return;
            }
            *state = *context->GetOnlyState();
            context->states = OffsetOf(state);
            state->freq = static_cast<quint8>(state->freq < MAX_FREQ / 4 - 1 ? state->freq * 2 : MAX_FREQ - 4);
            context->totalFreq = static_cast<quint16>(state->freq + this->initialEscape + (minCount > 3 ? 1 : 0));
        }

        const quint32 weight = 2 * foundFreq * (context->totalFreq + 6);
        const quint32 total = rest + context->totalFreq;
        quint32 newFreq = 0;
        if(weight < 6 * total)
        {
            newFreq = 1 + (weight > total ? 1 : 0) + (weight >= 4 * total ? 1 : 0);
            context->totalFreq += 3;
        }
        else
        {
            newFreq = 4 + (weight >= 9 * total ? 1 : 0) + (weight >= 12 * total ? 1 : 0) + (weight >= 15 * total ? 1 : 0);
            context->totalFreq = static_cast<quint16>(context->totalFreq + newFreq);
        }
        NPpmdState& added = GetStates(context)[count];
        added.symbol = foundSymbol;
        added.freq = static_cast<quint8>(newFreq);
        added.SetSuccessor(successor);
        context->count = static_cast<quint16>(count + 1);
    }
    this->minContext = At<NPpmd7Context>(foundSuccessor);
    this->maxContext = this->minContext;
}

void NPpmd7Model::Rescale()
{
    const quint32 oldCount = this->minContext->count;
    quint32 sum = 0;
    quint32 droppedCount = 0;
    quint32 escapeFreq = HalveFreqs(sum, droppedCount);
    if(droppedCount > 0)
    {
        NPpmdState* const states = GetStates(this->minContext);
        this->minContext->count = static_cast<quint16>(oldCount - droppedCount);
        const quint32 oldUnits = (oldCount + 1) >> 1;
        if(this->minContext->count == 1)
        {
            NPpmdState last = *states;
            do
            {
                last.freq = static_cast<quint8>(last.freq - (last.freq >> 1));
                escapeFreq >>= 1;
            } while(escapeFreq > 1);
            InsertNode(states, ToIndex(oldUnits));
            this->foundState = this->minContext->GetOnlyState();
            *this->foundState = last;
            return;
        }
        const quint32 newUnits = (this->minContext->count + 1U) >> 1;
        if(oldUnits != newUnits)
        {
            this->minContext->states = OffsetOf(ShrinkUnits(states, oldUnits, newUnits));
        }
    }
    this->minContext->totalFreq = static_cast<quint16>(sum + escapeFreq - (escapeFreq >> 1));
    this->foundState = GetStates(this->minContext);
}

void NPpmd7Model::OnEscape()
{
    this->highBitsFlag = GetHighFlag(this->foundState->symbol);
}

quint16& NPpmd7Model::GetBinaryProb()
{
    const NPpmdState* const state = this->minContext->GetOnlyState();
    this->highBitsFlag = GetHighFlag(this->foundState->symbol);
    const quint32 suffixCount = At<NPpmd7Context>(this->minContext->suffix)->count;
    const quint32 index = this->previousSuccess + this->countToBinary[suffixCount - 1] + this->highBitsFlag + 2 * GetHighFlag(state->symbol) + ((static_cast<quint32>(this->runLength) >> 26) & 0x20);
    return this->binaryProbs[state->freq - 1U][index];
}

NPpmdSee& NPpmd7Model::GetEscape(quint32 maskedCount, quint32& escapeFreq)
{
    const quint32 count = this->minContext->count;
    if(count == 256)
    {
        escapeFreq = 1;
        return this->fixedSee;
    }
    const quint32 freshCount = count - maskedCount;
    const quint32 suffixCount = At<NPpmd7Context>(this->minContext->suffix)->count;
    const quint32 index = (freshCount < suffixCount - count ? 1 : 0) + (this->minContext->totalFreq < 11 * count ? 2 : 0) + (maskedCount > freshCount ? 4 : 0) + this->highBitsFlag;
    NPpmdSee& see = this->sees[this->countToSee[freshCount - 1]][index];
    const quint32 mean = see.sum >> see.shift;
    see.sum = static_cast<quint16>(see.sum - mean);
    escapeFreq = std::max(mean, 1U);
    return see;
}

void NPpmd7Model::MoveToNextContext()
{
    const quint32 successor = this->foundState->GetSuccessor();
    if(this->orderFall == 0 && successor > OffsetOf(this->text))
    {
        this->minContext = At<NPpmd7Context>(successor);
        this->maxContext = this->minContext;
    }
    else
    {
        UpdateModel();
    }
}

void NPpmd7Model::UpdateFirst()
{
    this->previousSuccess = 2U * this->foundState->freq > this->minContext->totalFreq ? 1 : 0;
    this->runLength += static_cast<qint32>(this->previousSuccess);
    this->minContext->totalFreq += 4;
    this->foundState->freq += 4;
    if(this->foundState->freq > MAX_FREQ)
    {
        Rescale();
    }
    MoveToNextContext();
}

void NPpmd7Model::UpdateOther()
{
    NPpmdState* state = this->foundState;
    state->freq += 4;
    this->minContext->totalFreq += 4;
    if(state[0].freq > state[-1].freq)
    {
        std::swap(state[0], state[-1]);
        state--;
        this->foundState = state;
        if(state->freq > MAX_FREQ)
        {
            Rescale();
        }
    }
    MoveToNextContext();
}

void NPpmd7Model::UpdateBinary()
{
    this->foundState->freq = static_cast<quint8>(this->foundState->freq + (this->foundState->freq < 128 ? 1 : 0));
    this->previousSuccess = 1;
    this->runLength++;
    MoveToNextContext();
}

void NPpmd7Model::UpdateAfterEscape()
{
    this->minContext->totalFreq += 4;
    this->foundState->freq += 4;
    if(this->foundState->freq > MAX_FREQ)
    {
        Rescale();
    }
    this->runLength = this->initialRun;
    UpdateModel();
}

}
