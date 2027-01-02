#pragma once

#include "NInputBuffer.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The run lengths of Compact Pro: 0x81, 0x82, and a count repeat the byte before.
class NMacRunDecoder final : public NWindowDecoder
{
public:
    explicit NMacRunDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    [[nodiscard]] std::optional<quint8> ReadByte();

    NInputPtr input;
    std::optional<quint8> next; // a byte after the first mark that was not the second one
    quint8 last = 0;
};

}
