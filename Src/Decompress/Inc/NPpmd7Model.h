#pragma once

#include "NPpmdModel.h"

namespace NoAdZip
{

struct NPpmd7Context
{
    quint16 count;
    quint16 totalFreq;
    quint32 states;
    quint32 suffix; // the same context without its first byte

    [[nodiscard]] quint32 GetCount() const
    {
        return this->count;
    }
    void SetCount(quint32 newCount)
    {
        this->count = static_cast<quint16>(newCount);
    }
    // A context with one symbol stores it in place of totalFreq and states.
    [[nodiscard]] NPpmdState* GetOnlyState()
    {
        return reinterpret_cast<NPpmdState*>(&this->totalFreq);
    }
};
static_assert(sizeof(NPpmd7Context) == 12);

// PPMd variant H, used by 7z and RAR 3
class NPpmd7Model final : public NPpmdModel<NPpmd7Model, NPpmd7Context>
{
    friend class NPpmdModel<NPpmd7Model, NPpmd7Context>;

public:
    static constexpr quint32 MIN_ORDER = 2;
    static constexpr quint32 MAX_ORDER = 64;
    static constexpr quint32 MIN_MEMORY = 1U << 11;
    static constexpr quint32 MAX_MEMORY = 0xFFFFFFFF - 12 * 3;

    NPpmd7Model();

    // Allocates the memory and starts with an empty model.
    void Start(quint32 order, quint32 memorySize);
    [[nodiscard]] bool IsStarted() const;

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
    [[nodiscard]] NPpmd7Context* CreateSuccessors(bool skipsFirst);
    void Rescale();

    std::array<quint8, 256> countToSee{};
    std::array<std::array<quint16, 64>, 128> binaryProbs{};
    std::array<std::array<NPpmdSee, 16>, 25> sees{};
    quint32 highBitsFlag = 0;
};

}
