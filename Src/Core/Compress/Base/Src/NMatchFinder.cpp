#include "NMatchFinder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 THREE_BYTES = 0xFFFFFF;
constexpr unsigned MIN_HASH_BITS = 10;
constexpr unsigned MAX_HASH_BITS_CHAIN = 21;
constexpr unsigned MAX_HASH_BITS_TREE = 22;
constexpr unsigned MIN_ROW_BITS = 4;
constexpr size_t PREFETCH_DISTANCE = 8;

}

NMatchFinder::NMatchFinder(std::span<const quint8> data, quint32 windowSize)
    : data(data)
    , windowSize(windowSize)
    // A small file does not need a table for the whole window.
    , windowMask(std::bit_ceil(static_cast<quint32>(std::min<size_t>(windowSize, data.size()) + 1)) - 1)
{
}

unsigned NMatchFinder::GetHashBits(unsigned maxBits) const
{
    const unsigned bits = std::clamp(static_cast<unsigned>(std::bit_width(this->windowMask)), MIN_HASH_BITS, maxBits);
    return bits;
}

NChainFinder::NChainFinder(std::span<const quint8> data, const NSettings& settings)
    : NMatchFinder(data, settings.windowSize)
    , settings(settings)
    , hashBits(GetHashBits(MAX_HASH_BITS_CHAIN))
    , heads(size_t{ 1 } << this->hashBits, EMPTY)
    , chain(size_t{ this->windowMask } + 1)
{
    if(settings.canUseThreeBytes)
    {
        this->threeHeads.resize(size_t{ 1 } << THREE_BITS, EMPTY);
    }
}

void NChainFinder::AddUntil(size_t position)
{
    const size_t end = std::min(position, this->data.size() < HASH_BYTES ? 0 : this->data.size() - HASH_BYTES + 1);
    for(; this->pos < end; this->pos++)
    {
        const quint32 value = qFromLittleEndian<quint32>(this->data.data() + this->pos);
        quint32& head = this->heads[Hash(value, this->hashBits)];
        this->chain[this->pos & this->windowMask] = head;
        head = this->pos + 1;
        if(!this->threeHeads.empty())
        {
            this->threeHeads[Hash(value & THREE_BYTES, THREE_BITS)] = this->pos + 1;
        }
    }
}

NMatch NChainFinder::Find(size_t position, quint32 minLength)
{
    AddUntil(position);
    NMatch best;
    const quint32 limit = static_cast<quint32>(std::min<size_t>(this->settings.maxLength, this->data.size() - position));
    if(limit < HASH_BYTES || minLength >= limit)
    {
        return best;
    }
    const quint8* const current = this->data.data() + position;
    const quint32 value = qFromLittleEndian<quint32>(current);
    const quint32 lowest = position > this->windowSize ? static_cast<quint32>(position) - this->windowSize : 0;
    quint32 bestLength = std::max<quint32>(minLength, HASH_BYTES - 1);

    quint32 candidate = this->heads[Hash(value, this->hashBits)];
    for(quint32 left = this->settings.depth; left > 0 && candidate > lowest; left--)
    {
        const quint32 start = candidate - 1;
        const quint8* const other = this->data.data() + start;
        // To be longer, the match also has to continue after the best length.
        if(other[bestLength] == current[bestLength] && qFromLittleEndian<quint32>(other) == value)
        {
            const quint32 length = static_cast<quint32>(CountEqual(other, current, limit));
            if(length > bestLength)
            {
                bestLength = length;
                best = { length, static_cast<quint32>(position) - start };
                if(length >= this->settings.niceLength || length == limit)
                {
                    break;
                }
            }
        }
        const quint32 next = this->chain[start & this->windowMask];
        if(next >= candidate)
        {
            break; // the item was used again by a later position
        }
        candidate = next;
    }

    if(best.length == 0 && !this->threeHeads.empty() && minLength < 3)
    {
        const quint32 near = this->threeHeads[Hash(value & THREE_BYTES, THREE_BITS)];
        if(near > lowest)
        {
            const quint32 distance = static_cast<quint32>(position) - (near - 1);
            if(distance <= THREE_MAX_DISTANCE && CountEqual(this->data.data() + near - 1, current, 3) == 3)
            {
                best = { 3, distance };
            }
        }
    }
    return best;
}

NRowFinder::NRowFinder(std::span<const quint8> data, const NSettings& settings)
    : NMatchFinder(data, settings.windowSize)
    , settings(settings)
    , rowBits(std::clamp(static_cast<unsigned>(std::bit_width(this->windowMask / ROW_SIZE)), MIN_ROW_BITS, settings.maxRowBits))
    , hashEnd(data.size() < sizeof(quint64) ? 0 : data.size() - sizeof(quint64) + 1)
    , hashShift(64 - 8 * settings.hashBytes)
    , rows(size_t{ 1 } << this->rowBits)
{
    FillHashes();
}

void NRowFinder::FillHashes()
{
    const size_t end = std::min(this->pos + PREFETCH_DISTANCE, this->hashEnd);
    for(size_t position = this->pos; position < end; position++)
    {
        this->nextHashes[position % PREFETCH_DISTANCE] = GetHash(this->data.data() + position);
    }
}

NTreeFinder::NTreeFinder(std::span<const quint8> data, const NSettings& settings)
    : NMatchFinder(data, settings.windowSize)
    , settings(settings)
    , hashBits(GetHashBits(MAX_HASH_BITS_TREE))
    , heads(size_t{ 1 } << this->hashBits, EMPTY)
    , children((size_t{ this->windowMask } + 1) * 2)
    , threeHeads(size_t{ 1 } << THREE_BITS, EMPTY)
{
    if(settings.minLength == 2)
    {
        this->twoHeads.resize(size_t{ 1 } << TWO_BITS, EMPTY);
    }
}

size_t NTreeFinder::Find(NMatch* matches)
{
    const size_t count = Advance<true>(matches);
    return count;
}

void NTreeFinder::Skip(size_t count)
{
    for(; count > 0; count--)
    {
        Advance<false>(nullptr);
    }
}

template <bool IS_FINDING>
size_t NTreeFinder::Advance(NMatch* matches)
{
    const quint32 position = this->pos++;
    const quint8* const bytes = this->data.data();
    const quint8* const current = bytes + position;
    const quint32 limit = static_cast<quint32>(std::min<size_t>(this->settings.maxLength, this->data.size() - position));
    if(limit < HASH_BYTES)
    {
        return 0; // the last bytes are not worth it
    }
    const quint32 value = qFromLittleEndian<quint32>(current);
    // The memory for the next positions is on its way while this one is compared.
    if(limit > PREFETCH_DISTANCE + HASH_BYTES)
    {
        const auto getHead = [this, current](size_t distance) -> const quint32&
        {
            return this->heads[Hash(qFromLittleEndian<quint32>(current + distance), this->hashBits)];
        };
        __builtin_prefetch(&getHead(PREFETCH_DISTANCE), 1);
        const quint32 next = getHead(PREFETCH_DISTANCE / 2);
        if(next != EMPTY)
        {
            __builtin_prefetch(&this->children[((next - 1) & this->windowMask) * size_t{ 2 }], 1);
            __builtin_prefetch(bytes + next - 1);
        }
    }
    const quint32 lowest = position > this->windowSize ? position - this->windowSize : 0;
    size_t count = 0;
    quint32 bestLength = 0;

    // The nearest match with 2 and with 3 bytes
    const auto tryShort = [&](quint32& head, quint32 minLength)
    {
        if constexpr(IS_FINDING)
        {
            if(head > lowest)
            {
                const quint32 start = head - 1;
                const quint32 length = static_cast<quint32>(CountEqual(bytes + start, current, limit));
                if(length >= minLength && length > bestLength)
                {
                    bestLength = length;
                    matches[count++] = { length, position - start };
                }
            }
        }
        head = position + 1;
    };
    if(!this->twoHeads.empty())
    {
        tryShort(this->twoHeads[value & 0xFFFF], 2);
    }
    tryShort(this->threeHeads[Hash(value & THREE_BYTES, THREE_BITS)], 3);

    quint32& head = this->heads[Hash(value, this->hashBits)];
    quint32 candidate = head;
    head = position + 1;

    // Walk down the tree and split it into the parts below and above the current data, which becomes the new root.
    quint32* smaller = &this->children[(position & this->windowMask) * size_t{ 2 }];
    quint32* larger = smaller + 1;
    quint32 smallerLength = 0;
    quint32 largerLength = 0;
    quint32 left = this->settings.depth;
    while(true)
    {
        if(candidate <= lowest || left == 0)
        {
            *smaller = EMPTY;
            *larger = EMPTY;
            break;
        }
        left--;
        const quint32 start = candidate - 1;
        const quint8* const other = bytes + start;
        quint32* const pair = &this->children[(start & this->windowMask) * size_t{ 2 }];
        quint32 length = std::min(smallerLength, largerLength);
        length += static_cast<quint32>(CountEqual(other + length, current + length, limit - length));
        if constexpr(IS_FINDING)
        {
            if(length > bestLength)
            {
                bestLength = length;
                matches[count++] = { length, position - start };
            }
        }
        if(length == limit)
        {
            // Equal as far as it matters: take the place of the old position.
            *smaller = pair[0];
            *larger = pair[1];
            break;
        }
        if(other[length] < current[length])
        {
            *smaller = candidate;
            smaller = pair + 1;
            candidate = *smaller;
            smallerLength = length;
        }
        else
        {
            *larger = candidate;
            larger = pair;
            candidate = *larger;
            largerLength = length;
        }
    }
    return count;
}

}
