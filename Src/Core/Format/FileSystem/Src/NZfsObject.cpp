#include "NZfsObject.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 BRANCH_SHIFT = 17;
constexpr size_t BRANCH_SIZE = size_t{ 1 } << BRANCH_SHIFT;
constexpr size_t BRANCH_POINTERS = BRANCH_SIZE / NZfsStore::POINTER_SIZE;

}

NZfsObject::NZfsObject(NZfsStore& store, NType type, size_t maxPointers)
    : store(store)
    , type(type)
    , maxPointers(maxPointers)
    , levels(1)
    , usedBefore(store.GetSums().used)
{
}

void NZfsObject::Add(const NPointer& pointer)
{
    this->blockCount++;
    if(this->levels.front().size() == BRANCH_POINTERS)
    {
        WriteBranch(0);
    }
    this->levels.front().push_back(pointer);
}

void NZfsObject::AddBlock(const std::vector<quint8>& data, quint64 count)
{
    const NPointer pointer = this->store.Write(data, { this->type, 0, count });
    Add(pointer);
}

void NZfsObject::WriteBranch(size_t level)
{
    const std::vector<NPointer> pointers = std::exchange(this->levels[level], {});
    std::vector<quint8> block(BRANCH_SIZE);
    quint64 count = 0;
    for(size_t index = 0; index < pointers.size(); index++)
    {
        std::ranges::copy(pointers[index], block.begin() + static_cast<ptrdiff_t>(index * NZfsStore::POINTER_SIZE));
        count += NZfsStore::GetCount(pointers[index]);
    }
    const bool isHole = std::ranges::all_of(pointers, &NZfsStore::IsHole);
    const NPointer pointer = isHole ? NPointer{} : this->store.Write(block, { this->type, static_cast<int>(level) + 1, count });
    if(level + 1 == this->levels.size())
    {
        this->levels.emplace_back();
    }
    else if(this->levels[level + 1].size() == BRANCH_POINTERS)
    {
        WriteBranch(level + 1);
    }
    this->levels[level + 1].push_back(pointer);
}

NZfsObject::NResult NZfsObject::Finish(int minLevels)
{
    if(this->blockCount == 0)
    {
        Add({});
    }
    size_t level = 0;
    while(level + 1 < this->levels.size() || this->levels[level].size() > this->maxPointers || static_cast<int>(level) + 1 < minLevels)
    {
        WriteBranch(level);
        level++;
    }
    NResult result;
    result.pointers = this->levels[level];
    result.levels = static_cast<int>(level) + 1;
    result.blockCount = this->blockCount;
    result.used = this->store.GetSums().used - this->usedBefore;
    return result;
}

size_t NZfsObject::GetMaxPointers(const NHead& head)
{
    constexpr size_t FIRST = 1;
    return head.bonusType == NType::ATTRIBUTES ? FIRST : FIRST + (MAX_BONUS - static_cast<size_t>(head.bonus.size())) / NZfsStore::POINTER_SIZE;
}

std::vector<quint8> NZfsObject::Describe(const NHead& head, const NResult& result)
{
    constexpr quint8 IS_IN_BYTES = 1;
    constexpr quint8 IS_COUNTED = 2;
    constexpr quint8 HAS_MORE = 4;
    constexpr size_t UNIT = 512;
    constexpr size_t HEADER_SIZE = 64;
    const size_t pointerCount = GetMaxPointers(head);
    NByteBuilder out;
    out.AddU8(static_cast<quint8>(head.type));
    out.AddU8(BRANCH_SHIFT);
    out.AddU8(static_cast<quint8>(result.levels));
    out.AddU8(static_cast<quint8>(pointerCount));
    out.AddU8(static_cast<quint8>(head.bonusType));
    out.AddLe(quint16{ 0 }); // the sums and the packing are as in the dataset
    out.AddU8(static_cast<quint8>(IS_IN_BYTES | (head.isCounted ? IS_COUNTED : 0) | (head.more ? HAS_MORE : 0)));
    out.AddLe(static_cast<quint16>(head.blockSize / UNIT));
    out.AddLe(static_cast<quint16>(head.bonus.size()));
    out.AddLe(quint32{ 0 });
    out.AddLe(result.blockCount - 1);
    out.AddLe(result.used);
    out.Pad(HEADER_SIZE);
    for(size_t index = 0; index < pointerCount; index++)
    {
        out.AddBytes(index < result.pointers.size() ? result.pointers[index] : NPointer{});
    }
    out.AddBytes(head.bonus);
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(SIZE);
    if(head.more)
    {
        std::ranges::copy(*head.more, bytes.end() - static_cast<ptrdiff_t>(NZfsStore::POINTER_SIZE));
    }
    return bytes;
}

}
