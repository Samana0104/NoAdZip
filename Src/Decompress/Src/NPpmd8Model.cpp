#include "NPpmd8Model.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 GetHighFlag(quint8 symbol)
{
    return symbol >= 0x40 ? NPpmd8Context::FLAG_HIGH_SYMBOL : 0;
}

}

NPpmd8Model::NPpmd8Model()
{
    quint8 value = 0;
    quint32 left = 1;
    for(quint8& index : this->countToIndex)
    {
        index = value;
        left--;
        if(left == 0)
        {
            value++;
            left = value > 4 ? value - 4U : 1U;
        }
    }
}

void NPpmd8Model::Start(quint32 order, quint32 memorySize, NRestoreMethod method)
{
    Allocate(memorySize);
    this->maxOrder = order;
    this->restoreMethod = method;
    Restart();
}

void NPpmd8Model::Restart()
{
    StartModel(this->maxOrder);
    size_t count = 0;
    for(size_t row = 0; row < this->binaryProbs.size(); row++)
    {
        while(this->countToIndex[count] == row)
        {
            count++;
        }
        for(size_t index = 0; index < this->binaryProbs[row].size(); index++)
        {
            this->binaryProbs[row][index] = static_cast<quint16>((1U << BINARY_BITS) - BINARY_START[index % 8] / (count + 1));
        }
    }
    count = 0;
    for(size_t row = 0; row < this->sees.size(); row++)
    {
        while(this->countToIndex[count + 3] == row + 3)
        {
            count++;
        }
        NPpmdSee see;
        see.shift = PERIOD_BITS - 4;
        see.sum = static_cast<quint16>((2 * count + 5) << see.shift);
        see.count = 7;
        this->sees[row].fill(see);
    }
}

void NPpmd8Model::GlueFreeBlocks()
{
    this->glueCount = 1U << 13;
    this->freeCounts.fill(0);
    if(this->lowUnit != this->highUnit)
    {
        reinterpret_cast<NFreeNode*>(this->lowUnit)->stamp = 0;
    }

    quint32 head = 0;
    quint32* previous = &head;
    for(quint32& list : this->freeLists)
    {
        quint32 next = list;
        list = 0;
        while(next != 0)
        {
            NFreeNode* const node = At<NFreeNode>(next);
            if(node->unitCount != 0)
            {
                *previous = next;
                previous = &node->next;
                NFreeNode* neighbor = node + node->unitCount;
                while(neighbor->stamp == FREE_STAMP)
                {
                    node->unitCount += neighbor->unitCount;
                    neighbor->unitCount = 0;
                    neighbor = node + node->unitCount;
                }
            }
            next = node->next;
        }
    }
    *previous = 0;

    while(head != 0)
    {
        NFreeNode* const node = At<NFreeNode>(head);
        head = node->next;
        if(node->unitCount != 0)
        {
            InsertBlock(node, node->unitCount);
        }
    }
}

void NPpmd8Model::FreeSpecialUnit(void* unit)
{
    if(unit != this->unitsStart)
    {
        InsertNode(unit, 0);
    }
    else
    {
        this->unitsStart += UNIT_SIZE;
    }
}

void* NPpmd8Model::MoveUnitsUp(void* block, quint32 unitCount)
{
    constexpr ptrdiff_t MAX_GAP = 16 * 1024;
    const quint32 index = ToIndex(unitCount);
    if(static_cast<quint8*>(block) > this->unitsStart + MAX_GAP || OffsetOf(block) > this->freeLists[index])
    {
        return block;
    }
    void* const moved = RemoveNode(index);
    std::memcpy(moved, block, size_t{ unitCount } * UNIT_SIZE);
    if(block != this->unitsStart)
    {
        InsertNode(block, index);
    }
    else
    {
        this->unitsStart += this->indexToUnits[index] * UNIT_SIZE;
    }
    return moved;
}

void NPpmd8Model::ExpandTextArea()
{
    std::array<quint32, INDEX_COUNT> counts{};
    if(this->lowUnit != this->highUnit)
    {
        reinterpret_cast<NFreeNode*>(this->lowUnit)->stamp = 0;
    }
    NFreeNode* node = reinterpret_cast<NFreeNode*>(this->unitsStart);
    while(node->stamp == FREE_STAMP)
    {
        node->stamp = 0;
        counts[ToIndex(node->unitCount)]++;
        node += node->unitCount;
    }
    this->unitsStart = reinterpret_cast<quint8*>(node);

    for(quint32 index = 0; index < INDEX_COUNT; index++)
    {
        quint32* next = &this->freeLists[index];
        while(counts[index] != 0)
        {
            node = At<NFreeNode>(*next);
            while(node->stamp == 0)
            {
                *next = node->next;
                node = At<NFreeNode>(*next);
                this->freeCounts[index]--;
                counts[index]--;
                if(counts[index] == 0)
                {
                    break;
                }
            }
            next = &node->next;
        }
    }
}

quint32 NPpmd8Model::GetUsedMemory() const
{
    quint32 freeUnits = 0;
    for(quint32 index = 0; index < INDEX_COUNT; index++)
    {
        freeUnits += this->freeCounts[index] * this->indexToUnits[index];
    }
    return this->size - static_cast<quint32>(this->highUnit - this->lowUnit) - static_cast<quint32>(this->unitsStart - this->text) - freeUnits * UNIT_SIZE;
}

void NPpmd8Model::Refresh(NPpmd8Context* context, quint32 oldUnits, quint32 scale)
{
    NPpmdState* state = static_cast<NPpmdState*>(ShrinkUnits(GetStates(context), oldUnits, (context->lastIndex + 2U) >> 1));
    context->states = OffsetOf(state);
    quint32 flags = (context->flags & (NPpmd8Context::FLAG_HIGH_PREVIOUS + NPpmd8Context::FLAG_RESCALED * scale)) + GetHighFlag(state->symbol);
    quint32 escapeFreq = context->totalFreq - state->freq;
    state->freq = static_cast<quint8>((state->freq + scale) >> scale);
    quint32 sum = state->freq;
    for(quint32 index = 0; index < context->lastIndex; index++)
    {
        state++;
        escapeFreq -= state->freq;
        state->freq = static_cast<quint8>((state->freq + scale) >> scale);
        sum += state->freq;
        flags |= GetHighFlag(state->symbol);
    }
    context->totalFreq = static_cast<quint16>(sum + ((escapeFreq + scale) >> scale));
    context->flags = static_cast<quint8>(flags);
}

// Turns a context into one with a single symbol. The caller frees the block of the states.
void NPpmd8Model::KeepOnlyState(NPpmd8Context* context)
{
    NPpmdState state = *GetStates(context);
    context->flags = static_cast<quint8>((context->flags & NPpmd8Context::FLAG_HIGH_PREVIOUS) + GetHighFlag(state.symbol));
    state.freq = static_cast<quint8>((state.freq + 11U) >> 3);
    *context->GetOnlyState() = state;
}

// Removes the contexts whose successors point into the text, which is about to be reused.
quint32 NPpmd8Model::CutOff(NPpmd8Context* context, quint32 order)
{
    constexpr quint32 KEPT_ORDER = 9;
    const quint32 unitsOffset = OffsetOf(this->unitsStart);
    if(context->lastIndex == 0)
    {
        NPpmdState* const state = context->GetOnlyState();
        if(state->GetSuccessor() >= unitsOffset)
        {
            const quint32 successor = order < this->maxOrder ? CutOff(At<NPpmd8Context>(state->GetSuccessor()), order + 1) : 0;
            state->SetSuccessor(successor);
            if(successor != 0 || order <= KEPT_ORDER)
            {
                const quint32 offset = OffsetOf(context);
                return offset;
            }
        }
        FreeSpecialUnit(context);
        return 0;
    }

    const quint32 units = (context->lastIndex + 2U) >> 1;
    context->states = OffsetOf(MoveUnitsUp(GetStates(context), units));
    NPpmdState* const states = GetStates(context);
    qint32 last = context->lastIndex;
    for(qint32 index = last; index >= 0; index--)
    {
        NPpmdState& state = states[index];
        // unitsStart moves while blocks are freed, so compare with its current value.
        if(state.GetSuccessor() < OffsetOf(this->unitsStart))
        {
            state.SetSuccessor(0);
            std::swap(state, states[last]);
            last--;
        }
        else
        {
            state.SetSuccessor(order < this->maxOrder ? CutOff(At<NPpmd8Context>(state.GetSuccessor()), order + 1) : 0);
        }
    }
    if(last != context->lastIndex && order != 0)
    {
        context->lastIndex = static_cast<quint8>(last);
        if(last < 0)
        {
            InsertNode(states, ToIndex(units));
            FreeSpecialUnit(context);
            return 0;
        }
        if(last == 0)
        {
            KeepOnlyState(context);
            InsertNode(states, ToIndex(units));
        }
        else
        {
            Refresh(context, units, context->totalFreq > 16 * last ? 1 : 0);
        }
    }
    const quint32 offset = OffsetOf(context);
    return offset;
}

void NPpmd8Model::RestoreModel(NPpmd8Context* changedContext)
{
    this->text = this->base + this->startOffset;
    NPpmd8Context* context = this->maxContext;
    for(; context != changedContext; context = At<NPpmd8Context>(context->suffix))
    {
        // Take back the symbol that UpdateModel just added.
        context->lastIndex--;
        if(context->lastIndex == 0)
        {
            NPpmdState* const states = GetStates(context);
            KeepOnlyState(context);
            FreeSpecialUnit(states);
        }
        else
        {
            Refresh(context, (context->lastIndex + 3U) >> 1, 0);
        }
    }
    for(; context != this->minContext; context = At<NPpmd8Context>(context->suffix))
    {
        if(context->lastIndex == 0)
        {
            NPpmdState* const state = context->GetOnlyState();
            state->freq = static_cast<quint8>(state->freq - (state->freq >> 1));
        }
        else
        {
            context->totalFreq += 4;
            if(context->totalFreq > 128 + 4 * context->lastIndex)
            {
                Refresh(context, (context->lastIndex + 2U) >> 1, 1);
            }
        }
    }

    if(this->restoreMethod == NRestoreMethod::RESTART || GetUsedMemory() < (this->size >> 1))
    {
        Restart();
        return;
    }
    while(this->maxContext->suffix != 0)
    {
        this->maxContext = At<NPpmd8Context>(this->maxContext->suffix);
    }
    do
    {
        static_cast<void>(CutOff(this->maxContext, 0));
        ExpandTextArea();
    } while(GetUsedMemory() > 3 * (this->size >> 2));
    this->glueCount = 0;
    this->orderFall = this->maxOrder;
}

NPpmd8Context* NPpmd8Model::CreateSuccessors(bool skipsFirst, NPpmdState* firstState, NPpmd8Context* context)
{
    const quint32 upBranch = this->foundState->GetSuccessor();
    const quint8 foundSymbol = this->foundState->symbol;
    std::array<NPpmdState*, MAX_ORDER + 1> pending;
    size_t pendingCount = 0;
    if(!skipsFirst)
    {
        pending[pendingCount++] = this->foundState;
    }
    while(context->suffix != 0)
    {
        context = At<NPpmd8Context>(context->suffix);
        NPpmdState* state = nullptr;
        if(firstState)
        {
            state = firstState;
            firstState = nullptr;
        }
        else if(context->lastIndex != 0)
        {
            state = FindState(GetStates(context), foundSymbol);
            if(state->freq < MAX_FREQ - 9)
            {
                state->freq++;
                context->totalFreq++;
            }
        }
        else
        {
            state = context->GetOnlyState();
            const bool isAlone = At<NPpmd8Context>(context->suffix)->lastIndex == 0;
            state->freq = static_cast<quint8>(state->freq + (isAlone && state->freq < 24 ? 1 : 0));
        }
        const quint32 successor = state->GetSuccessor();
        if(successor != upBranch)
        {
            context = At<NPpmd8Context>(successor);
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
    const quint8 flags = static_cast<quint8>((foundSymbol >= HIGH_SYMBOL ? NPpmd8Context::FLAG_HIGH_PREVIOUS : 0) + GetHighFlag(newState.symbol));
    if(context->lastIndex == 0)
    {
        newState.freq = context->GetOnlyState()->freq;
    }
    else
    {
        const quint32 freq = FindState(GetStates(context), newState.symbol)->freq - 1U;
        const quint32 rest = context->totalFreq - context->lastIndex - freq;
        newState.freq = static_cast<quint8>(1 + (2 * freq <= rest ? (5 * freq > rest ? 1 : 0) : (freq + 2 * rest - 3) / rest));
    }

    while(pendingCount > 0)
    {
        NPpmd8Context* const child = static_cast<NPpmd8Context*>(AllocateContext());
        if(!child)
        {
            return nullptr;
        }
        child->lastIndex = 0;
        child->flags = flags;
        *child->GetOnlyState() = newState;
        child->suffix = OffsetOf(context);
        pendingCount--;
        pending[pendingCount]->SetSuccessor(OffsetOf(child));
        context = child;
    }
    return context;
}

NPpmd8Context* NPpmd8Model::ReduceOrder(NPpmdState* firstState, NPpmd8Context* context)
{
    const NPpmd8Context* const startContext = context;
    const quint32 upBranch = OffsetOf(this->text);
    NPpmdState* state = nullptr;
    this->foundState->SetSuccessor(upBranch);
    this->orderFall++;
    while(true)
    {
        if(firstState)
        {
            context = At<NPpmd8Context>(context->suffix);
            state = firstState;
            firstState = nullptr;
        }
        else
        {
            if(context->suffix == 0)
            {
                return context;
            }
            context = At<NPpmd8Context>(context->suffix);
            if(context->lastIndex != 0)
            {
                state = FindState(GetStates(context), this->foundState->symbol);
                if(state->freq < MAX_FREQ - 9)
                {
                    state->freq += 2;
                    context->totalFreq += 2;
                }
            }
            else
            {
                state = context->GetOnlyState();
                state->freq = static_cast<quint8>(state->freq + (state->freq < 32 ? 1 : 0));
            }
        }
        if(state->GetSuccessor() != 0)
        {
            break;
        }
        state->SetSuccessor(upBranch);
        this->orderFall++;
    }

    if(state->GetSuccessor() <= upBranch)
    {
        NPpmdState* const oldFound = this->foundState;
        this->foundState = state;
        const NPpmd8Context* const successor = CreateSuccessors(false, nullptr, context);
        state->SetSuccessor(successor ? OffsetOf(successor) : 0);
        this->foundState = oldFound;
    }
    if(this->orderFall == 1 && startContext == this->maxContext)
    {
        this->foundState->SetSuccessor(state->GetSuccessor());
        this->text--;
    }
    return state->GetSuccessor() != 0 ? At<NPpmd8Context>(state->GetSuccessor()) : nullptr;
}

void NPpmd8Model::UpdateModel()
{
    const quint32 foundFreq = this->foundState->freq;
    const quint8 foundSymbol = this->foundState->symbol;
    quint32 foundSuccessor = this->foundState->GetSuccessor();
    NPpmdState* suffixState = nullptr;

    if(foundFreq < MAX_FREQ / 4 && this->minContext->suffix != 0)
    {
        NPpmd8Context* const suffix = At<NPpmd8Context>(this->minContext->suffix);
        if(suffix->lastIndex == 0)
        {
            suffixState = suffix->GetOnlyState();
            if(suffixState->freq < 32)
            {
                suffixState->freq++;
            }
        }
        else
        {
            NPpmdState* const states = GetStates(suffix);
            suffixState = FindState(states, foundSymbol);
            if(suffixState != states && suffixState[0].freq >= suffixState[-1].freq)
            {
                std::swap(suffixState[0], suffixState[-1]);
                suffixState--;
            }
            if(suffixState->freq < MAX_FREQ - 9)
            {
                suffixState->freq += 2;
                suffix->totalFreq += 2;
            }
        }
    }

    NPpmd8Context* context = this->maxContext;
    if(this->orderFall == 0 && foundSuccessor != 0)
    {
        NPpmd8Context* const next = CreateSuccessors(true, suffixState, this->minContext);
        if(!next)
        {
            this->foundState->SetSuccessor(0);
            RestoreModel(context);
        }
        else
        {
            this->foundState->SetSuccessor(OffsetOf(next));
            this->maxContext = next;
        }
        return;
    }

    *this->text++ = foundSymbol;
    quint32 successor = OffsetOf(this->text);
    if(this->text >= this->unitsStart)
    {
        RestoreModel(context);
        return;
    }
    if(foundSuccessor == 0 || foundSuccessor < OffsetOf(this->unitsStart))
    {
        const NPpmd8Context* const next = foundSuccessor == 0 ? ReduceOrder(suffixState, this->minContext) : CreateSuccessors(false, suffixState, this->minContext);
        if(!next)
        {
            RestoreModel(context);
            return;
        }
        foundSuccessor = OffsetOf(next);
    }
    this->orderFall--;
    if(this->orderFall == 0)
    {
        successor = foundSuccessor;
        this->text -= this->maxContext != this->minContext ? 1 : 0;
    }

    const quint32 minLastIndex = this->minContext->lastIndex;
    const quint32 rest = this->minContext->totalFreq - minLastIndex - foundFreq;
    for(; context != this->minContext; context = At<NPpmd8Context>(context->suffix))
    {
        const quint32 lastIndex = context->lastIndex;
        if(lastIndex != 0)
        {
            if((lastIndex & 1) != 0)
            {
                // The block is full.
                const quint32 oldUnits = (lastIndex + 1) >> 1;
                const quint32 index = ToIndex(oldUnits);
                if(index != ToIndex(oldUnits + 1))
                {
                    void* const larger = AllocateUnits(index + 1);
                    if(!larger)
                    {
                        RestoreModel(context);
                        return;
                    }
                    void* const old = GetStates(context);
                    std::memcpy(larger, old, size_t{ oldUnits } * UNIT_SIZE);
                    InsertNode(old, index);
                    context->states = OffsetOf(larger);
                }
            }
            context->totalFreq = static_cast<quint16>(context->totalFreq + (3 * lastIndex + 1 < minLastIndex ? 1 : 0));
        }
        else
        {
            NPpmdState* const state = static_cast<NPpmdState*>(AllocateUnits(0));
            if(!state)
            {
                RestoreModel(context);
                return;
            }
            *state = *context->GetOnlyState();
            context->states = OffsetOf(state);
            state->freq = static_cast<quint8>(state->freq < MAX_FREQ / 4 - 1 ? state->freq * 2 : MAX_FREQ - 4);
            context->totalFreq = static_cast<quint16>(state->freq + this->initialEscape + (minLastIndex > 2 ? 1 : 0));
        }

        const quint32 weight = 2 * foundFreq * (context->totalFreq + 6);
        const quint32 total = rest + context->totalFreq;
        quint32 newFreq = 0;
        if(weight < 6 * total)
        {
            newFreq = 1 + (weight > total ? 1 : 0) + (weight >= 4 * total ? 1 : 0);
            context->totalFreq += 4;
        }
        else
        {
            newFreq = 4 + (weight > 9 * total ? 1 : 0) + (weight > 12 * total ? 1 : 0) + (weight > 15 * total ? 1 : 0);
            context->totalFreq = static_cast<quint16>(context->totalFreq + newFreq);
        }
        NPpmdState& added = GetStates(context)[lastIndex + 1];
        added.symbol = foundSymbol;
        added.freq = static_cast<quint8>(newFreq);
        added.SetSuccessor(successor);
        context->flags |= GetHighFlag(foundSymbol);
        context->lastIndex = static_cast<quint8>(lastIndex + 1);
    }
    this->minContext = At<NPpmd8Context>(foundSuccessor);
    this->maxContext = this->minContext;
}

void NPpmd8Model::Rescale()
{
    const quint32 oldLastIndex = this->minContext->lastIndex;
    quint32 sum = 0;
    quint32 droppedCount = 0;
    const quint32 escapeFreq = HalveFreqs(sum, droppedCount);
    NPpmd8Context* const context = this->minContext;
    if(droppedCount > 0)
    {
        NPpmdState* states = GetStates(context);
        context->lastIndex = static_cast<quint8>(oldLastIndex - droppedCount);
        const quint32 oldUnits = (oldLastIndex + 2) >> 1;
        if(context->lastIndex == 0)
        {
            NPpmdState last = *states;
            last.freq = static_cast<quint8>(std::min((2 * last.freq + escapeFreq - 1) / escapeFreq, MAX_FREQ / 3));
            InsertNode(states, ToIndex(oldUnits));
            context->flags = static_cast<quint8>((context->flags & NPpmd8Context::FLAG_HIGH_PREVIOUS) + GetHighFlag(last.symbol));
            this->foundState = context->GetOnlyState();
            *this->foundState = last;
            return;
        }
        const quint32 newUnits = (context->lastIndex + 2U) >> 1;
        if(oldUnits != newUnits)
        {
            states = static_cast<NPpmdState*>(ShrinkUnits(states, oldUnits, newUnits));
            context->states = OffsetOf(states);
        }
        context->flags &= static_cast<quint8>(~NPpmd8Context::FLAG_HIGH_SYMBOL);
        for(quint32 index = 0; index <= context->lastIndex; index++)
        {
            context->flags |= GetHighFlag(states[index].symbol);
        }
    }
    context->totalFreq = static_cast<quint16>(sum + escapeFreq - (escapeFreq >> 1));
    context->flags |= NPpmd8Context::FLAG_RESCALED;
    this->foundState = GetStates(context);
}

void NPpmd8Model::OnEscape()
{
}

quint16& NPpmd8Model::GetBinaryProb()
{
    const quint32 freq = this->minContext->GetOnlyState()->freq;
    const quint32 suffixIndex = At<NPpmd8Context>(this->minContext->suffix)->lastIndex;
    const quint32 index = this->countToBinary[suffixIndex] + this->previousSuccess + this->minContext->flags + ((static_cast<quint32>(this->runLength) >> 26) & 0x20);
    return this->binaryProbs[this->countToIndex[freq - 1]][index];
}

NPpmdSee& NPpmd8Model::GetEscape(quint32 maskedCount, quint32& escapeFreq)
{
    const NPpmd8Context* const context = this->minContext;
    if(context->lastIndex == 0xFF)
    {
        escapeFreq = 1;
        return this->fixedSee;
    }
    const quint32 suffixIndex = At<NPpmd8Context>(context->suffix)->lastIndex;
    const quint32 index = (context->totalFreq > 11 * (context->lastIndex + 1U) ? 1 : 0) + (2U * context->lastIndex < suffixIndex + maskedCount - 1 ? 2 : 0) + context->flags;
    NPpmdSee& see = this->sees[this->countToIndex[context->lastIndex + 2U] - 3U][index];
    const quint32 mean = see.sum >> see.shift;
    see.sum = static_cast<quint16>(see.sum - mean);
    escapeFreq = std::max(mean, 1U);
    return see;
}

void NPpmd8Model::MoveToNextContext()
{
    const quint32 successor = this->foundState->GetSuccessor();
    if(this->orderFall == 0 && successor >= OffsetOf(this->unitsStart))
    {
        this->minContext = At<NPpmd8Context>(successor);
        this->maxContext = this->minContext;
    }
    else
    {
        UpdateModel();
        this->minContext = this->maxContext;
    }
}

void NPpmd8Model::UpdateFirst()
{
    this->previousSuccess = 2U * this->foundState->freq >= this->minContext->totalFreq ? 1 : 0;
    this->runLength += static_cast<qint32>(this->previousSuccess);
    this->minContext->totalFreq += 4;
    this->foundState->freq += 4;
    if(this->foundState->freq > MAX_FREQ)
    {
        Rescale();
    }
    MoveToNextContext();
}

void NPpmd8Model::UpdateOther()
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

void NPpmd8Model::UpdateBinary()
{
    this->foundState->freq = static_cast<quint8>(this->foundState->freq + (this->foundState->freq < 196 ? 1 : 0));
    this->previousSuccess = 1;
    this->runLength++;
    MoveToNextContext();
}

void NPpmd8Model::UpdateAfterEscape()
{
    this->minContext->totalFreq += 4;
    this->foundState->freq += 4;
    if(this->foundState->freq > MAX_FREQ)
    {
        Rescale();
    }
    this->runLength = this->initialRun;
    UpdateModel();
    this->minContext = this->maxContext;
}

}
