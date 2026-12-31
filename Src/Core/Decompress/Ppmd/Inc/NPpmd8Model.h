#pragma once

#include "NPpmdModel.h"

namespace NoAdZip
{

struct NPpmd8Context
{
    static constexpr quint8 FLAG_RESCALED = 0x04;
    static constexpr quint8 FLAG_HIGH_SYMBOL = 0x08;   // one of the symbols is 0x40 or above
    static constexpr quint8 FLAG_HIGH_PREVIOUS = 0x10; // the byte before is 0x40 or above

    quint8 lastIndex; // number of symbols - 1
    quint8 flags;
    quint16 totalFreq;
    quint32 states;
    quint32 suffix; // the same context without its first byte

    [[nodiscard]] quint32 GetCount() const
    {
        return this->lastIndex + 1U;
    }
    void SetCount(quint32 count)
    {
        this->lastIndex = static_cast<quint8>(count - 1);
    }
    // A context with one symbol stores it in place of totalFreq and states.
    [[nodiscard]] NPpmdState* GetOnlyState()
    {
        return reinterpret_cast<NPpmdState*>(&this->totalFreq);
    }
};
static_assert(sizeof(NPpmd8Context) == 12);

// PPMd variant I, used by zip
class NPpmd8Model final : public NPpmdModel<NPpmd8Model, NPpmd8Context>
{
    friend class NPpmdModel<NPpmd8Model, NPpmd8Context>;

public:
    // What the model does when its memory is full
    enum class NRestoreMethod
    {
        RESTART,
        CUT_OFF
    };

    static constexpr quint32 MIN_ORDER = 2;
    static constexpr quint32 MAX_ORDER = 16;

    NPpmd8Model();

    void Start(quint32 order, quint32 memorySize, NRestoreMethod method);

protected:
    void GlueFreeBlocks() override;

private:
    void Restart();
    void OnEscape();
    [[nodiscard]] quint16& GetBinaryProb();
    [[nodiscard]] NPpmdSee& GetEscape(quint32 maskedCount, quint32& escapeFreq);
    void UpdateFirst();
    void UpdateOther();
    void UpdateBinary();
    void UpdateAfterEscape();
    void MoveToNextContext();
    void UpdateModel();
    [[nodiscard]] NPpmd8Context* CreateSuccessors(bool skipsFirst, NPpmdState* firstState, NPpmd8Context* context);
    [[nodiscard]] NPpmd8Context* ReduceOrder(NPpmdState* firstState, NPpmd8Context* context);
    void Rescale();

    // Everything below frees memory when it is full.
    void RestoreModel(NPpmd8Context* changedContext);
    void Refresh(NPpmd8Context* context, quint32 oldUnits, quint32 scale);
    void KeepOnlyState(NPpmd8Context* context);
    [[nodiscard]] quint32 CutOff(NPpmd8Context* context, quint32 order);
    void ExpandTextArea();
    void FreeSpecialUnit(void* unit);
    [[nodiscard]] void* MoveUnitsUp(void* block, quint32 unitCount);
    [[nodiscard]] quint32 GetUsedMemory() const;

    NRestoreMethod restoreMethod = NRestoreMethod::RESTART;
    std::array<quint8, 260> countToIndex{};
    std::array<std::array<quint16, 64>, 25> binaryProbs{};
    std::array<std::array<NPpmdSee, 32>, 24> sees{};
};

}
