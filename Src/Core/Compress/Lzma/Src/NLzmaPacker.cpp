#include "NLzmaPacker.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MIN_MATCH = NLzmaModel::MIN_MATCH;
constexpr quint32 MAX_MATCH = NLzmaModel::MAX_MATCH;
constexpr size_t MAX_NODES = 4096;
constexpr int UPDATE_INTERVAL = 128; // matches until the prices are calculated again
constexpr size_t FAST_STEPS = 4096;
constexpr unsigned MAX_ROW_BITS = 16;

// LZMA2 chunks
constexpr size_t MAX_CHUNK_SIZE = 1U << 21;
constexpr size_t MAX_PACKED_SIZE = 1U << 16;
constexpr size_t PACKED_MARGIN = 64; // more than one step can add
constexpr quint8 CONTROL_COPY_RESET = 0x01;
constexpr quint8 CONTROL_COPY = 0x02;
constexpr quint8 CONTROL_PACKED = 0x80;
constexpr quint8 CONTROL_STATE_RESET = 0xA0;
constexpr quint8 CONTROL_NEW_PROPS = 0xC0;
constexpr quint8 CONTROL_NEW_DICTIONARY = 0xE0;

}

NLzmaPacker::NSettings NLzmaPacker::GetSettings(NPackLevel level)
{
    constexpr size_t MEGA = 1024 * 1024;
    NSettings settings;
    switch(level)
    {
    case NPackLevel::FAST:
        settings = { {}, 4 * MEGA, 8 * MEGA, 64, 8, true };
        break;
    case NPackLevel::NORMAL:
        settings = { {}, 8 * MEGA, 16 * MEGA, 48, 36, false };
        break;
    case NPackLevel::BEST:
        settings = { {}, 32 * MEGA, 64 * MEGA, 128, 128, false };
        break;
    }
    return settings;
}

quint64 NLzmaPacker::GetMemory(const NSettings& settings)
{
    constexpr quint64 HASH_MEMORY = 20ULL * 1024 * 1024;
    const quint64 itemSize = settings.isFast ? 0 : 8;
    return settings.blockSize * 2 + settings.dictionarySize * itemSize + HASH_MEMORY;
}

NLzmaPacker::NLzmaPacker(std::span<const quint8> data, const NSettings& settings, const NPackMonitor* monitor)
    : data(data)
    , settings(settings)
    , posMask((size_t{ 1 } << settings.props.posBits) - 1)
    , literalPosMask((size_t{ 1 } << settings.props.literalPosBits) - 1)
    , monitor(monitor)
{
    const quint32 windowSize = settings.dictionarySize - 1; // needs half of the memory for a power of two
    if(settings.isFast)
    {
        constexpr unsigned HASH_BYTES = 5;
        this->rowFinder.emplace(data, NRowFinder::NSettings{ windowSize, settings.depth, settings.niceLength, MAX_MATCH, MAX_ROW_BITS, HASH_BYTES });
    }
    else
    {
        this->treeFinder.emplace(data, NTreeFinder::NSettings{ windowSize, settings.depth, settings.niceLength, MIN_MATCH });
        this->nodes.resize(MAX_NODES + MAX_MATCH * 2 + 2);
    }
    this->model.SetProps(settings.props);
    ResetState();
}

void NLzmaPacker::ResetState()
{
    this->model.Reset();
    this->reps.fill(0);
    this->state = 0;
    this->leftUntilUpdate = 0;
}

std::vector<quint8> NLzmaPacker::PackLzma2()
{
    std::vector<quint8> out;
    out.reserve(this->data.size() / 2);
    bool isFirst = true;
    bool needsProps = true;
    bool needsReset = false;
    while(this->pos < this->data.size())
    {
        const size_t start = this->pos;
        this->range.Reset();
        while(this->pos < this->data.size() && this->pos - start <= MAX_CHUNK_SIZE - MAX_MATCH && this->range.GetSize() <= MAX_PACKED_SIZE - PACKED_MARGIN)
        {
            if(this->nextStep == this->steps.size())
            {
                Parse();
            }
            Encode(this->steps[this->nextStep++]);
        }
        this->range.Finish();
        const std::vector<quint8>& packed = this->range.GetBytes();
        size_t size = this->pos - start;
        if(packed.size() < size)
        {
            const quint8 control = isFirst ? CONTROL_NEW_DICTIONARY : needsProps ? CONTROL_NEW_PROPS
                                                                  : needsReset   ? CONTROL_STATE_RESET
                                                                                 : CONTROL_PACKED;
            out.push_back(static_cast<quint8>(control | ((size - 1) >> 16)));
            out.push_back(static_cast<quint8>((size - 1) >> 8));
            out.push_back(static_cast<quint8>(size - 1));
            out.push_back(static_cast<quint8>((packed.size() - 1) >> 8));
            out.push_back(static_cast<quint8>(packed.size() - 1));
            if(control >= CONTROL_NEW_PROPS)
            {
                out.push_back(this->settings.props.ToByte());
                needsProps = false;
            }
            out.insert(out.end(), packed.begin(), packed.end());
            needsReset = false;
            isFirst = false;
            continue;
        }

        // Store the data as it is. The decoder does not see what the model learned from it.
        size_t copyPos = start;
        while(size > 0)
        {
            const size_t count = std::min(size, MAX_PACKED_SIZE);
            out.push_back(isFirst ? CONTROL_COPY_RESET : CONTROL_COPY);
            out.push_back(static_cast<quint8>((count - 1) >> 8));
            out.push_back(static_cast<quint8>(count - 1));
            const std::span<const quint8> part = this->data.subspan(copyPos, count);
            out.insert(out.end(), part.begin(), part.end());
            isFirst = false;
            copyPos += count;
            size -= count;
        }
        ResetState();
        needsReset = true;
    }
    ReportProgress();
    return out;
}

std::vector<quint8> NLzmaPacker::PackLzma(bool hasEnd)
{
    this->range.Reset();
    while(this->pos < this->data.size())
    {
        if(this->nextStep == this->steps.size())
        {
            Parse();
        }
        Encode(this->steps[this->nextStep++]);
    }
    if(hasEnd)
    {
        EncodeMatch(NLzmaModel::END_MARKER, MIN_MATCH);
    }
    this->range.Finish();
    std::vector<quint8> result = this->range.GetBytes();
    ReportProgress();
    return result;
}

void NLzmaPacker::ReportProgress()
{
    if(this->monitor)
    {
        this->monitor->Advance(this->pos - this->reportedPos);
        this->reportedPos = this->pos;
    }
}

void NLzmaPacker::Parse()
{
    constexpr size_t REPORT_SIZE = 64 * 1024;
    if(this->pos - this->reportedPos >= REPORT_SIZE)
    {
        ReportProgress();
    }
    this->steps.clear();
    this->nextStep = 0;
    this->parsePos = this->pos;
    if(this->settings.isFast)
    {
        ParseFast();
    }
    else
    {
        ParseByPrice();
    }
}

NMatch NLzmaPacker::FindRow(size_t position)
{
    const NMatch match = this->rowFinder->Find(position, 0);
    return match;
}

void NLzmaPacker::ParseFast()
{
    constexpr quint32 MIN_FAR_LENGTH = 4;
    NReps distances = this->reps;
    NMatch next;
    bool hasNext = false;
    while(this->parsePos < this->data.size() && this->steps.size() < FAST_STEPS)
    {
        const quint32 limit = static_cast<quint32>(std::min<size_t>(MAX_MATCH, this->data.size() - this->parsePos));
        const NMatch match = hasNext ? next : FindRow(this->parsePos);
        hasNext = false;

        quint32 repLength = 0;
        size_t rep = 0;
        for(size_t index = 0; index < distances.size(); index++)
        {
            const quint8* const current = this->data.data() + this->parsePos;
            if(distances[index] >= this->parsePos || limit < MIN_MATCH || std::memcmp(current, current - distances[index] - 1, MIN_MATCH) != 0)
            {
                continue;
            }
            const quint32 length = static_cast<quint32>(NMatchFinder::CountEqual(current - distances[index] - 1, current, limit));
            if(length > repLength)
            {
                repLength = length;
                rep = index;
            }
        }
        // Distances that were used before cost much less than new ones.
        const quint32 repBonus = match.distance >= (1U << 15) ? 3 : match.distance >= (1U << 9) ? 2
                                                                                                : 1;
        const bool isRepBetter = repLength >= MIN_MATCH && repLength + repBonus >= match.length;
        if(isRepBetter)
        {
            this->steps.push_back({ repLength, distances[rep] + 1 });
            std::rotate(distances.begin(), distances.begin() + static_cast<ptrdiff_t>(rep), distances.begin() + static_cast<ptrdiff_t>(rep) + 1);
            this->parsePos += repLength;
            continue;
        }
        bool isMatchUsed = match.length >= MIN_FAR_LENGTH;
        if(isMatchUsed && match.length < this->settings.niceLength && this->parsePos + 1 < this->data.size())
        {
            // Wait if the next position has something better.
            next = FindRow(this->parsePos + 1);
            hasNext = true;
            const bool isNextBetter = next.length > match.length + 1 || (next.length > match.length && next.distance / 4 < match.distance) || (next.length == match.length && next.distance < match.distance / 64);
            isMatchUsed = !isNextBetter;
        }
        if(isMatchUsed)
        {
            hasNext = false;
            this->steps.push_back({ match.length, match.distance });
            std::rotate(distances.begin(), distances.end() - 1, distances.end());
            distances[0] = match.distance - 1;
            this->parsePos += match.length;
        }
        else
        {
            const bool isSameByte = distances[0] < this->parsePos && this->data[this->parsePos] == this->data[this->parsePos - distances[0] - 1];
            this->steps.push_back({ 1, isSameByte ? distances[0] + 1 : 0 });
            this->parsePos++;
        }
    }
}

void NLzmaPacker::FindMatches()
{
    this->matchCount = this->treeFinder->Find(this->matches.data());
    if(this->matchCount > 0)
    {
        // The finder stops at the nice length.
        NMatch& last = this->matches[this->matchCount - 1];
        if(last.length >= this->settings.niceLength)
        {
            const size_t limit = std::min<size_t>(MAX_MATCH, this->data.size() - this->parsePos);
            const quint8* const current = this->data.data() + this->parsePos;
            last.length = static_cast<quint32>(NMatchFinder::CountEqual(current - last.distance, current, limit));
        }
    }
}

void NLzmaPacker::SkipMatches(size_t count)
{
    this->treeFinder->Skip(count);
}

quint32 NLzmaPacker::GetRepLength(size_t pos, quint32 distance, quint32 limit) const
{
    quint32 length = 0;
    if(distance < pos)
    {
        const quint8* const current = this->data.data() + pos;
        length = static_cast<quint32>(NMatchFinder::CountEqual(current - distance - 1, current, limit));
    }
    return length;
}

quint32 NLzmaPacker::GetNextState(quint32 state, const NStep& step, bool isRep)
{
    const bool isAfterLiteral = state < NLzmaModel::LITERAL_STATE_COUNT;
    quint32 next = 0;
    if(step.distance == 0)
    {
        next = NLzmaModel::LITERAL_NEXT[state];
    }
    else if(step.length == 1)
    {
        next = isAfterLiteral ? 9 : 11;
    }
    else if(isRep)
    {
        next = isAfterLiteral ? 8 : 11;
    }
    else
    {
        next = isAfterLiteral ? 7 : 10;
    }
    return next;
}

void NLzmaPacker::EnterNode(size_t index)
{
    NNode& node = this->nodes[index];
    const NNode& previous = this->nodes[node.previous];
    quint32 newState = previous.state;
    NReps newReps = previous.reps;
    if(node.first.length > 0)
    {
        const auto rep = std::find(newReps.begin(), newReps.end(), node.first.distance - 1);
        const bool isRep = node.first.distance > 0 && rep != newReps.end();
        newState = GetNextState(newState, node.first, isRep);
        if(node.first.distance > 0)
        {
            const auto last = isRep ? rep : newReps.end() - 1;
            std::rotate(newReps.begin(), last, last + 1);
            newReps[0] = node.first.distance - 1;
        }
    }
    if(node.tailLength > 0)
    {
        newState = GetNextState(NLzmaModel::LITERAL_NEXT[newState], { node.tailLength, newReps[0] + 1 }, true);
    }
    node.state = newState;
    node.reps = newReps;
}

void NLzmaPacker::TryStep(size_t index, quint32 price, size_t previous, const NStep& first, quint32 tailLength)
{
    while(this->lastNode < index)
    {
        this->lastNode++;
        this->nodes[this->lastNode].price = NLzmaPrices::MAX_PRICE;
    }
    NNode& node = this->nodes[index];
    if(price < node.price)
    {
        node.price = price;
        node.previous = static_cast<quint32>(previous);
        node.first = first;
        node.tailLength = tailLength;
    }
}

void NLzmaPacker::TryTail(size_t index, size_t stepEnd, quint32 price, quint32 state, const NStep& first, quint32 distance)
{
    const size_t literalPos = this->pos + stepEnd;
    const size_t tailPos = literalPos + 1;
    if(tailPos + MIN_MATCH > this->data.size())
    {
        return;
    }
    const quint32 limit = static_cast<quint32>(std::min<size_t>(this->settings.niceLength, this->data.size() - tailPos));
    const quint32 length = GetRepLength(tailPos, distance, limit);
    if(length < MIN_MATCH)
    {
        return;
    }
    const size_t literalPosState = literalPos & this->posMask;
    price += NLzmaPrices::GetBit(this->model.probs.isMatch[state][literalPosState], 0) + GetLiteralPrice(literalPos, state, distance);
    state = NLzmaModel::LITERAL_NEXT[state];
    const size_t posState = tailPos & this->posMask;
    price += NLzmaPrices::GetBit(this->model.probs.isMatch[state][posState], 1) + GetRepPrice(0, length, state, posState);
    TryStep(stepEnd + 1 + length, price, index, first, length);
}

const NLzmaModel::NProb* NLzmaPacker::GetLiteralProbs(size_t pos) const
{
    const quint32 previous = pos > 0 ? this->data[pos - 1] : 0;
    const size_t context = ((pos & this->literalPosMask) << this->settings.props.literalContextBits) + (previous >> (8 - this->settings.props.literalContextBits));
    return this->model.literals.data() + NLzmaModel::LITERAL_PROB_COUNT * context;
}

quint32 NLzmaPacker::GetLiteralPrice(size_t pos, quint32 state, quint32 distance) const
{
    const NLzmaModel::NProb* const probs = GetLiteralProbs(pos);
    quint32 price = 0;
    if(state < NLzmaModel::LITERAL_STATE_COUNT)
    {
        price = NLzmaPrices::GetLiteral(probs, this->data[pos]);
    }
    else
    {
        price = NLzmaPrices::GetMatchedLiteral(probs, this->data[pos], this->data[pos - distance - 1]);
    }
    return price;
}

// Without the bits that say that this is a match
quint32 NLzmaPacker::GetRepPrice(size_t rep, quint32 length, quint32 state, size_t posState) const
{
    const NLzmaModel::NProbs& probs = this->model.probs;
    quint32 price = NLzmaPrices::GetBit(probs.isRep[state], 1) + this->prices.GetRepLength(length, posState);
    if(rep == 0)
    {
        price += NLzmaPrices::GetBit(probs.isRep0[state], 0) + NLzmaPrices::GetBit(probs.isRep0Long[state][posState], 1);
    }
    else
    {
        price += NLzmaPrices::GetBit(probs.isRep0[state], 1);
        price += NLzmaPrices::GetBit(probs.isRep1[state], rep == 1 ? 0 : 1);
        if(rep > 1)
        {
            price += NLzmaPrices::GetBit(probs.isRep2[state], rep == 2 ? 0 : 1);
        }
    }
    return price;
}

void NLzmaPacker::ParseByPrice()
{
    if(this->leftUntilUpdate <= 0)
    {
        this->prices.Update(this->model, this->settings.props);
        this->leftUntilUpdate = UPDATE_INTERVAL;
    }
    const NLzmaModel::NProbs& probs = this->model.probs;
    const quint32 niceLength = this->settings.niceLength;

    this->lastNode = 0;
    this->nodes[0].price = 0;
    this->nodes[0].state = this->state;
    this->nodes[0].reps = this->reps;
    std::optional<NStep> longStep; // ends this part

    size_t index = 0;
    while(true)
    {
        // index: the current node, and also the distance from the start of this part
        if(index > 0)
        {
            EnterNode(index);
        }
        if(!this->hasMatches)
        {
            FindMatches();
            this->hasMatches = true;
        }
        const NNode node = this->nodes[index];
        const size_t position = this->parsePos;
        const quint32 left = static_cast<quint32>(std::min<size_t>(MAX_MATCH, this->data.size() - position));

        // Long matches are always good. Take them at once.
        const quint32 mainLength = this->matchCount > 0 ? this->matches[this->matchCount - 1].length : 0;
        std::array<quint32, NLzmaModel::REP_COUNT> repLengths;
        size_t bestRep = 0;
        for(size_t rep = 0; rep < repLengths.size(); rep++)
        {
            repLengths[rep] = GetRepLength(position, node.reps[rep], left);
            bestRep = repLengths[rep] > repLengths[bestRep] ? rep : bestRep;
        }
        if(repLengths[bestRep] >= niceLength)
        {
            longStep = { repLengths[bestRep], node.reps[bestRep] + 1 };
            break;
        }
        if(mainLength >= niceLength)
        {
            longStep = { mainLength, this->matches[this->matchCount - 1].distance };
            break;
        }

        const size_t posState = position & this->posMask;
        const NLzmaModel::NProb isMatch = probs.isMatch[node.state][posState];
        const quint32 literalPrice = node.price + NLzmaPrices::GetBit(isMatch, 0) + GetLiteralPrice(position, node.state, node.reps[0]);
        const quint32 matchPrice = node.price + NLzmaPrices::GetBit(isMatch, 1);
        const quint32 repPrice = matchPrice + NLzmaPrices::GetBit(probs.isRep[node.state], 1);

        TryStep(index + 1, literalPrice, index, { 1, 0 }, 0);
        if(repLengths[0] > 0)
        {
            const quint32 price = repPrice + NLzmaPrices::GetBit(probs.isRep0[node.state], 0) + NLzmaPrices::GetBit(probs.isRep0Long[node.state][posState], 0);
            TryStep(index + 1, price, index, { 1, node.reps[0] + 1 }, 0);
        }
        else if(position > node.reps[0])
        {
            TryTail(index, index, node.price, node.state, { 0, 0 }, node.reps[0]);
        }

        for(size_t rep = 0; rep < repLengths.size(); rep++)
        {
            if(repLengths[rep] < MIN_MATCH)
            {
                continue;
            }
            const quint32 basePrice = matchPrice + GetRepPrice(rep, MIN_MATCH, node.state, posState) - this->prices.GetRepLength(MIN_MATCH, posState);
            const NStep longest{ repLengths[rep], node.reps[rep] + 1 };
            for(quint32 length = longest.length; length >= MIN_MATCH; length--)
            {
                TryStep(index + length, basePrice + this->prices.GetRepLength(length, posState), index, { length, longest.distance }, 0);
            }
            TryTail(index, index + longest.length, basePrice + this->prices.GetRepLength(longest.length, posState), GetNextState(node.state, longest, true), longest, node.reps[rep]);
        }

        const quint32 newPrice = matchPrice + NLzmaPrices::GetBit(probs.isRep[node.state], 0);
        // Shorter matches than the last distance offers are not worth a new distance.
        quint32 length = std::max(MIN_MATCH, repLengths[0] + 1);
        for(size_t item = 0; item < this->matchCount; item++)
        {
            const NMatch match = this->matches[item];
            for(; length <= match.length; length++)
            {
                const quint32 price = newPrice + this->prices.GetMatchLength(length, posState) + this->prices.GetDistance(match.distance - 1, length);
                TryStep(index + length, price, index, { length, match.distance }, 0);
                if(length == match.length)
                {
                    const NStep step{ length, match.distance };
                    TryTail(index, index + length, price, GetNextState(node.state, step, false), step, match.distance - 1);
                }
            }
        }

        index++;
        this->parsePos++;
        this->hasMatches = false;
        if(this->parsePos == this->data.size() || index >= MAX_NODES || index == this->lastNode)
        {
            // All ways meet here, or this part is long enough.
            break;
        }
    }

    // Walk back from the end, then turn the steps around.
    const size_t end = index;
    while(index > 0)
    {
        const NNode& node = this->nodes[index];
        if(node.tailLength > 0)
        {
            // Encode looks up the distance of the tail, which is the one before the literal.
            quint32 distance = node.first.distance;
            if(node.first.length == 0)
            {
                distance = this->nodes[node.previous].reps[0] + 1;
            }
            this->steps.push_back({ node.tailLength, distance });
            this->steps.push_back({ 1, 0 });
        }
        if(node.first.length > 0)
        {
            this->steps.push_back(node.first);
        }
        index = node.previous;
    }
    std::reverse(this->steps.begin(), this->steps.end());
    this->lastNode = end;
    if(longStep)
    {
        this->steps.push_back(*longStep);
        SkipMatches(longStep->length - 1);
        this->parsePos += longStep->length;
        this->hasMatches = false;
    }
}

void NLzmaPacker::Encode(const NStep& step)
{
    const size_t posState = this->pos & this->posMask;
    NLzmaModel::NProb& isMatch = this->model.probs.isMatch[this->state][posState];
    // A single byte needs the last distance. It can be another one than planned after the state was reset.
    if(step.distance == 0 || (step.length == 1 && this->reps[0] != step.distance - 1))
    {
        this->range.EncodeBit(isMatch, 0);
        EncodeLiteral();
        this->pos++;
        return;
    }

    const auto rep = std::find(this->reps.begin(), this->reps.end(), step.distance - 1);
    if(rep == this->reps.end())
    {
        EncodeMatch(step.distance - 1, step.length);
        this->pos += step.length;
        return;
    }

    NLzmaModel::NProbs& probs = this->model.probs;
    this->range.EncodeBit(isMatch, 1);
    this->range.EncodeBit(probs.isRep[this->state], 1);
    const size_t index = static_cast<size_t>(rep - this->reps.begin());
    this->range.EncodeBit(probs.isRep0[this->state], index > 0 ? 1 : 0);
    if(index == 0)
    {
        this->range.EncodeBit(probs.isRep0Long[this->state][posState], step.length > 1 ? 1 : 0);
    }
    else
    {
        this->range.EncodeBit(probs.isRep1[this->state], index > 1 ? 1 : 0);
        if(index > 1)
        {
            this->range.EncodeBit(probs.isRep2[this->state], index > 2 ? 1 : 0);
        }
        std::rotate(this->reps.begin(), rep, rep + 1);
    }
    if(step.length > 1)
    {
        EncodeLength(probs.repLength, step.length, posState);
        this->leftUntilUpdate--;
    }
    this->state = GetNextState(this->state, step, true);
    this->pos += step.length;
}

void NLzmaPacker::EncodeLiteral()
{
    NLzmaModel::NProb* const probs = const_cast<NLzmaModel::NProb*>(GetLiteralProbs(this->pos));
    const quint32 literal = this->data[this->pos];
    if(this->state < NLzmaModel::LITERAL_STATE_COUNT)
    {
        this->range.EncodeTree<8>(probs, literal);
    }
    else
    {
        quint32 matchByte = this->data[this->pos - this->reps[0] - 1];
        quint32 offset = 0x100;
        quint32 node = 1;
        for(int index = 7; index >= 0; index--)
        {
            matchByte <<= 1;
            const quint32 matchBit = matchByte & offset;
            const quint32 bit = (literal >> index) & 1;
            this->range.EncodeBit(probs[offset + matchBit + node], bit);
            node = node * 2 + bit;
            offset &= ~(matchBit ^ (0 - bit));
        }
    }
    this->state = NLzmaModel::LITERAL_NEXT[this->state];
}

void NLzmaPacker::EncodeMatch(quint32 distance, quint32 length)
{
    const size_t posState = this->pos & this->posMask;
    NLzmaModel::NProbs& probs = this->model.probs;
    this->range.EncodeBit(probs.isMatch[this->state][posState], 1);
    this->range.EncodeBit(probs.isRep[this->state], 0);
    EncodeLength(probs.matchLength, length, posState);

    const size_t lengthState = std::min<size_t>(length - MIN_MATCH, NLzmaModel::LENGTH_STATE_COUNT - 1);
    const quint32 slot = NLzmaPrices::GetSlot(distance);
    this->range.EncodeTree<6>(probs.slot[lengthState].data(), slot);
    if(slot >= 4)
    {
        const unsigned extraBits = (slot >> 1) - 1;
        const quint32 base = (2 | (slot & 1)) << extraBits;
        const quint32 extra = distance - base;
        if(slot < NLzmaModel::FIRST_ALIGN_SLOT)
        {
            this->range.EncodeReverseTree(probs.special.data() + base - slot, extraBits, extra);
        }
        else
        {
            this->range.EncodeDirectBits(extra >> NLzmaModel::ALIGN_BITS, extraBits - NLzmaModel::ALIGN_BITS);
            this->range.EncodeReverseTree(probs.align.data(), NLzmaModel::ALIGN_BITS, extra & 0xF);
        }
    }
    std::rotate(this->reps.begin(), this->reps.end() - 1, this->reps.end());
    this->reps[0] = distance;
    this->state = GetNextState(this->state, { length, distance + 1 == 0 ? 1 : distance + 1 }, false);
    this->leftUntilUpdate--;
}

void NLzmaPacker::EncodeLength(NLzmaModel::NLengthProbs& probs, quint32 length, size_t posState)
{
    quint32 value = length - MIN_MATCH;
    if(value < 8)
    {
        this->range.EncodeBit(probs.isMid, 0);
        this->range.EncodeTree<3>(probs.low[posState].data(), value);
        return;
    }
    value -= 8;
    this->range.EncodeBit(probs.isMid, 1);
    if(value < 8)
    {
        this->range.EncodeBit(probs.isHigh, 0);
        this->range.EncodeTree<3>(probs.mid[posState].data(), value);
        return;
    }
    this->range.EncodeBit(probs.isHigh, 1);
    this->range.EncodeTree<8>(probs.high.data(), value - 8);
}

}
