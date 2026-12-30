#include "NPpmdAllocator.h"

namespace NoAdZip
{

NPpmdAllocator::NPpmdAllocator()
{
    quint32 unitCount = 0;
    for(quint32 index = 0; index < INDEX_COUNT; index++)
    {
        const quint32 step = index >= 12 ? 4 : index / 4 + 1;
        for(quint32 count = 0; count < step; count++)
        {
            this->unitsToIndex[unitCount++] = static_cast<quint8>(index);
        }
        this->indexToUnits[index] = static_cast<quint8>(unitCount);
    }
}

void NPpmdAllocator::Allocate(quint32 newSize)
{
    if(newSize != this->size)
    {
        this->memory.reset();
        this->size = 0;
        // One more unit at the end works as a guard while joining blocks.
        this->startOffset = 4 - (newSize & 3);
        this->memory = std::make_unique<quint8[]>(size_t{ this->startOffset } + newSize + UNIT_SIZE);
        this->base = this->memory.get();
        this->size = newSize;
    }
}

void NPpmdAllocator::ResetHeap()
{
    this->freeLists.fill(0);
    this->freeCounts.fill(0);
    this->text = this->base + this->startOffset;
    this->highUnit = this->text + this->size;
    this->lowUnit = this->highUnit - this->size / 8 / UNIT_SIZE * 7 * UNIT_SIZE;
    this->unitsStart = this->lowUnit;
    this->glueCount = 0;
}

void NPpmdAllocator::InsertNode(void* node, quint32 index)
{
    NFreeNode* const freeNode = static_cast<NFreeNode*>(node);
    freeNode->stamp = FREE_STAMP;
    freeNode->next = this->freeLists[index];
    freeNode->unitCount = this->indexToUnits[index];
    this->freeLists[index] = OffsetOf(node);
    this->freeCounts[index]++;
}

void* NPpmdAllocator::RemoveNode(quint32 index)
{
    NFreeNode* const node = At<NFreeNode>(this->freeLists[index]);
    this->freeLists[index] = node->next;
    this->freeCounts[index]--;
    return node;
}

void NPpmdAllocator::InsertBlock(NFreeNode* node, quint32 unitCount)
{
    while(unitCount > MAX_UNITS)
    {
        InsertNode(node, INDEX_COUNT - 1);
        node += MAX_UNITS;
        unitCount -= MAX_UNITS;
    }
    quint32 index = ToIndex(unitCount);
    if(this->indexToUnits[index] != unitCount)
    {
        index--;
        const quint32 firstCount = this->indexToUnits[index];
        InsertNode(node + firstCount, unitCount - firstCount - 1);
    }
    InsertNode(node, index);
}

void NPpmdAllocator::SplitBlock(void* block, quint32 oldIndex, quint32 newIndex)
{
    const quint32 newCount = this->indexToUnits[newIndex];
    InsertBlock(static_cast<NFreeNode*>(block) + newCount, this->indexToUnits[oldIndex] - newCount);
}

void* NPpmdAllocator::AllocateRare(quint32 index)
{
    if(this->glueCount == 0)
    {
        GlueFreeBlocks();
        if(this->freeLists[index] != 0)
        {
            void* const block = RemoveNode(index);
            return block;
        }
    }
    quint32 larger = index;
    do
    {
        larger++;
        if(larger == INDEX_COUNT)
        {
            const quint32 bytes = this->indexToUnits[index] * UNIT_SIZE;
            this->glueCount--;
            if(static_cast<quint32>(this->unitsStart - this->text) <= bytes)
            {
                return nullptr;
            }
            this->unitsStart -= bytes;
            return this->unitsStart;
        }
    } while(this->freeLists[larger] == 0);
    void* const block = RemoveNode(larger);
    SplitBlock(block, larger, index);
    return block;
}

void* NPpmdAllocator::AllocateUnits(quint32 index)
{
    void* block = nullptr;
    const quint32 bytes = this->indexToUnits[index] * UNIT_SIZE;
    if(this->freeLists[index] != 0)
    {
        block = RemoveNode(index);
    }
    else if(bytes <= static_cast<quint32>(this->highUnit - this->lowUnit))
    {
        block = this->lowUnit;
        this->lowUnit += bytes;
    }
    else
    {
        block = AllocateRare(index);
    }
    return block;
}

void* NPpmdAllocator::AllocateContext()
{
    void* block = nullptr;
    if(this->highUnit != this->lowUnit)
    {
        this->highUnit -= UNIT_SIZE;
        block = this->highUnit;
    }
    else if(this->freeLists[0] != 0)
    {
        block = RemoveNode(0);
    }
    else
    {
        block = AllocateRare(0);
    }
    return block;
}

void* NPpmdAllocator::ShrinkUnits(void* block, quint32 oldCount, quint32 newCount)
{
    const quint32 oldIndex = ToIndex(oldCount);
    const quint32 newIndex = ToIndex(newCount);
    if(oldIndex == newIndex)
    {
        return block;
    }
    if(this->freeLists[newIndex] != 0)
    {
        void* const smaller = RemoveNode(newIndex);
        std::memcpy(smaller, block, size_t{ newCount } * UNIT_SIZE);
        InsertNode(block, oldIndex);
        return smaller;
    }
    SplitBlock(block, oldIndex, newIndex);
    return block;
}

}
