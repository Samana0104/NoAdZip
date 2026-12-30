#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A symbol that was seen in a context
struct NPpmdState
{
    quint8 symbol;
    quint8 freq;
    std::array<quint16, 2> successorHalves; // offset of the next context or of the text, kept in halves to make this 6 bytes

    [[nodiscard]] quint32 GetSuccessor() const
    {
        return this->successorHalves[0] | (static_cast<quint32>(this->successorHalves[1]) << 16);
    }

    void SetSuccessor(quint32 offset)
    {
        this->successorHalves = { static_cast<quint16>(offset), static_cast<quint16>(offset >> 16) };
    }
};
static_assert(sizeof(NPpmdState) == 6);

// Adapts the escape probability.
struct NPpmdSee
{
    static constexpr quint8 PERIOD_BITS = 7;

    quint16 sum = 0;
    quint8 shift = PERIOD_BITS;
    quint8 count = 64;

    void Update()
    {
        if(this->shift < PERIOD_BITS && --this->count == 0)
        {
            this->sum = static_cast<quint16>(this->sum << 1);
            this->count = static_cast<quint8>(3U << this->shift);
            this->shift++;
        }
    }
};

// The memory of a PPMd model. When it is full, the model starts over, and that must happen at the same symbol
// as in the encoder. So blocks are handed out in exactly the same order as in the original PPMd by Dmitry Shkarin.
// Offsets are relative to base, 0 means none.
class NPpmdAllocator
{
public:
    NPpmdAllocator();
    virtual ~NPpmdAllocator() = default;
    NPpmdAllocator(const NPpmdAllocator&) = delete;
    NPpmdAllocator& operator=(const NPpmdAllocator&) = delete;

protected:
    static constexpr quint32 UNIT_SIZE = 12;
    static constexpr quint32 INDEX_COUNT = 38; // number of block sizes
    static constexpr quint32 MAX_UNITS = 128;
    static constexpr quint32 FREE_STAMP = 0xFFFFFFFF;

    struct NFreeNode
    {
        quint32 stamp;
        quint32 next;
        quint32 unitCount;
    };
    static_assert(sizeof(NFreeNode) == UNIT_SIZE);

    void Allocate(quint32 newSize);
    void ResetHeap();

    template <typename T>
    [[nodiscard]] T* At(quint32 offset) const
    {
        return reinterpret_cast<T*>(this->base + offset);
    }
    [[nodiscard]] quint32 OffsetOf(const void* pointer) const
    {
        return static_cast<quint32>(static_cast<const quint8*>(pointer) - this->base);
    }

    // Joins neighboring free blocks. The two PPMd variants do this in a different order.
    virtual void GlueFreeBlocks() = 0;

    [[nodiscard]] quint32 ToIndex(quint32 unitCount) const
    {
        return this->unitsToIndex[unitCount - 1];
    }
    void InsertNode(void* node, quint32 index);
    [[nodiscard]] void* RemoveNode(quint32 index);
    // Puts a block of any size into the free lists.
    void InsertBlock(NFreeNode* node, quint32 unitCount);
    void SplitBlock(void* block, quint32 oldIndex, quint32 newIndex);
    // These return nullptr when the memory is full.
    [[nodiscard]] void* AllocateUnits(quint32 index);
    [[nodiscard]] void* AllocateRare(quint32 index);
    [[nodiscard]] void* AllocateContext();
    [[nodiscard]] void* ShrinkUnits(void* block, quint32 oldCount, quint32 newCount);

    quint8* base = nullptr;
    quint32 size = 0;
    quint32 startOffset = 0;
    quint8* text = nullptr;       // end of the text, which grows up from the start
    quint8* unitsStart = nullptr; // start of the blocks
    quint8* lowUnit = nullptr;    // unused memory between the blocks and the contexts
    quint8* highUnit = nullptr;
    quint32 glueCount = 0;
    std::array<quint32, INDEX_COUNT> freeLists{};
    std::array<quint32, INDEX_COUNT> freeCounts{};
    std::array<quint8, INDEX_COUNT> indexToUnits{};
    std::array<quint8, MAX_UNITS> unitsToIndex{};

private:
    std::unique_ptr<quint8[]> memory;
};

}
