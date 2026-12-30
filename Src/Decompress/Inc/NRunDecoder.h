#pragma once

#include "NInputBuffer.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The run lengths of ARC: 0x90 and a count repeat the byte before.
class NRunDecoder final : public NWindowDecoder
{
public:
    explicit NRunDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    NInputPtr input;
    quint8 last = 0;
};

}
