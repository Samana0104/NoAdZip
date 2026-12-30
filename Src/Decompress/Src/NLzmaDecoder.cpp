#include "NLzmaDecoder.h"

namespace NoAdZip
{

NLzmaDecoder::NLzmaDecoder(NInputPtr input, const NLzmaProps& props, quint32 dictionarySize, std::optional<quint64> size)
    : NLzmaDecoder(std::move(input), size ? static_cast<quint32>(std::min<quint64>(dictionarySize, *size)) : dictionarySize)
{
    this->leftSize = size;
    SetProps(props);
}

NLzmaDecoder::NLzmaDecoder(NInputPtr input, quint32 dictionarySize)
    : NWindowDecoder(std::max(dictionarySize, MIN_DICTIONARY_SIZE), NLzmaModel::MAX_MATCH)
    , input(std::move(input))
{
}

void NLzmaDecoder::SetProps(const NLzmaProps& newProps)
{
    this->props = newProps;
    this->model.SetProps(newProps);
    ResetState();
}

void NLzmaDecoder::ResetState()
{
    this->model.Reset();
    this->reps.fill(0);
    this->state = 0;
}

void NLzmaDecoder::ResetPosition()
{
    this->positionBase = this->writePos % MOVE_ALIGNMENT;
    this->dictionaryStart = this->writePos;
}

void NLzmaDecoder::StartRange()
{
    this->input->Fill();
    this->range.Start(this->input->pos);
    this->input->pos = this->range.pos;
    this->input->CheckEnd();
}

void NLzmaDecoder::Decode()
{
    if(!this->isStarted)
    {
        StartRange();
        this->isStarted = true;
    }

    const size_t start = this->writePos;
    size_t limit = this->writeLimit;
    if(this->leftSize)
    {
        limit = static_cast<size_t>(std::min<quint64>(limit, start + *this->leftSize));
    }
    const bool hasMore = DecodeUntil(limit);
    if(this->leftSize)
    {
        const quint64 count = this->writePos - start;
        if(count > *this->leftSize || (!hasMore && count < *this->leftSize))
        {
            ThrowDamaged();
        }
        *this->leftSize -= count;
        this->isFinished = *this->leftSize == 0;
    }
    else
    {
        this->isFinished = !hasMore;
    }
    if(this->isFinished)
    {
        this->input->CheckEnd();
    }
}

quint32 NLzmaDecoder::DecodeLength(NRangeDecoder& rc, NLzmaModel::NLengthProbs& probs, size_t posState)
{
    quint32 length = 0;
    if(!rc.DecodeBit(probs.isMid))
    {
        length = rc.DecodeTree<3>(probs.low[posState].data()) - 8;
    }
    else if(!rc.DecodeBit(probs.isHigh))
    {
        length = rc.DecodeTree<3>(probs.mid[posState].data());
    }
    else
    {
        length = rc.DecodeTree<8>(probs.high.data()) - 256 + 16;
    }
    return length + NLzmaModel::MIN_MATCH;
}

bool NLzmaDecoder::DecodeUntil(size_t limit)
{
    // Work on copies, so the compiler can keep them in registers.
    NRangeDecoder rc = this->range;
    rc.pos = this->input->pos;
    NLzmaModel::NProbs& p = this->model.probs;
    NLzmaModel::NProb* const literals = this->model.literals.data();
    const unsigned literalContextShift = 8 - this->props.literalContextBits;
    const unsigned literalContextBits = this->props.literalContextBits;
    const size_t literalPosMask = (size_t{ 1 } << this->props.literalPosBits) - 1;
    const size_t posMask = (size_t{ 1 } << this->props.posBits) - 1;
    const size_t base = this->positionBase;
    quint8* const data = this->window;
    size_t position = this->writePos;
    const size_t firstPosition = this->dictionaryStart;
    quint32 currentState = this->state;
    std::array<quint32, NLzmaModel::REP_COUNT> distances = this->reps;
    bool hasMore = true;

    while(position < limit)
    {
        if(this->input->end - rc.pos < static_cast<ptrdiff_t>(NInputBuffer::MIN_AVAILABLE)) [[unlikely]]
        {
            this->input->pos = rc.pos;
            this->input->Fill();
            rc.pos = this->input->pos;
        }

        const size_t posState = (position - base) & posMask;
        if(!rc.DecodeBit(p.isMatch[currentState][posState]))
        {
            const quint32 previous = position != firstPosition ? data[position - 1] : 0;
            const size_t context = (((position - base) & literalPosMask) << literalContextBits) + (previous >> literalContextShift);
            NLzmaModel::NProb* const probs = literals + NLzmaModel::LITERAL_PROB_COUNT * context;
            quint32 symbol = 1;
            if(currentState < NLzmaModel::LITERAL_STATE_COUNT)
            {
                symbol = rc.DecodeTree<8>(probs);
            }
            else
            {
                // After a match, the byte that would have continued it helps to predict the literal.
                if(distances[0] >= position)
                {
                    ThrowDamaged();
                }
                quint32 matchByte = data[position - distances[0] - 1];
                quint32 offset = 0x100;
                for(int bit = 0; bit < 8; bit++)
                {
                    matchByte <<= 1;
                    const quint32 matchBit = matchByte & offset;
                    rc.AppendBit(probs[offset + matchBit + symbol], symbol);
                    offset &= ~(matchBit ^ (0 - (symbol & 1)));
                }
            }
            data[position++] = static_cast<quint8>(symbol);
            currentState = NLzmaModel::LITERAL_NEXT[currentState];
            continue;
        }

        size_t length = 0;
        if(rc.DecodeBit(p.isRep[currentState]))
        {
            if(!rc.DecodeBit(p.isRep0[currentState]))
            {
                if(!rc.DecodeBit(p.isRep0Long[currentState][posState]))
                {
                    if(distances[0] >= position)
                    {
                        ThrowDamaged();
                    }
                    data[position] = data[position - distances[0] - 1];
                    position++;
                    currentState = currentState < NLzmaModel::LITERAL_STATE_COUNT ? 9 : 11;
                    continue;
                }
            }
            else
            {
                quint32 distance = distances[1];
                if(rc.DecodeBit(p.isRep1[currentState]))
                {
                    if(rc.DecodeBit(p.isRep2[currentState]))
                    {
                        distance = distances[3];
                        distances[3] = distances[2];
                    }
                    else
                    {
                        distance = distances[2];
                    }
                    distances[2] = distances[1];
                }
                distances[1] = distances[0];
                distances[0] = distance;
            }
            length = DecodeLength(rc, p.repLength, posState);
            currentState = currentState < NLzmaModel::LITERAL_STATE_COUNT ? 8 : 11;
        }
        else
        {
            length = DecodeLength(rc, p.matchLength, posState);
            currentState = currentState < NLzmaModel::LITERAL_STATE_COUNT ? 7 : 10;

            const size_t lengthState = std::min<size_t>(length - NLzmaModel::MIN_MATCH, NLzmaModel::LENGTH_STATE_COUNT - 1);
            const quint32 slot = rc.DecodeTree<6>(p.slot[lengthState].data()) - 64;
            quint32 distance = slot;
            if(slot >= 4)
            {
                const unsigned extraBits = (slot >> 1) - 1;
                distance = (2 | (slot & 1)) << extraBits;
                if(slot < NLzmaModel::FIRST_ALIGN_SLOT)
                {
                    distance += rc.DecodeReverseTree(p.special.data() + distance - slot, extraBits);
                }
                else
                {
                    distance += rc.DecodeDirectBits(extraBits - NLzmaModel::ALIGN_BITS) << NLzmaModel::ALIGN_BITS;
                    distance += rc.DecodeReverseTree(p.align.data(), NLzmaModel::ALIGN_BITS);
                }
            }
            if(distance == NLzmaModel::END_MARKER)
            {
                rc.Normalize();
                if(!rc.IsFinished())
                {
                    ThrowDamaged();
                }
                hasMore = false;
                break;
            }
            distances[3] = distances[2];
            distances[2] = distances[1];
            distances[1] = distances[0];
            distances[0] = distance;
        }

        const size_t distance = size_t{ distances[0] } + 1;
        if(distance > position)
        {
            ThrowDamaged();
        }
        CopyMatchTo(data + position, distance, length);
        position += length;
    }

    this->writePos = position;
    // The window can move from now on. A new dictionary is always used at once.
    this->dictionaryStart = std::numeric_limits<size_t>::max();
    this->state = currentState;
    this->reps = distances;
    this->range = rc;
    this->input->pos = rc.pos;
    return hasMore;
}

}
