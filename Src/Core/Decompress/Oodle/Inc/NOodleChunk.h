#pragma once

#include "NOodleInput.h"
#include "NOodleOutput.h"

namespace NoAdZip
{

// Unpacks one chunk of up to 128 KiB. The chunk must be filled completely, unless its size is not known.
class NOodleChunk final
{
public:
    NOodleChunk() = delete;

    // mode: how literals are stored. isEndKnown: false if the chunk can be shorter than the output
    static void UnpackKraken(NOodleInput input, NOodleOutput& out, unsigned mode, bool isEndKnown = true);
    // Selkie is the same with fewer features.
    static void UnpackMermaid(NOodleInput input, NOodleOutput& out, unsigned mode);
    static void UnpackLeviathan(NOodleInput input, NOodleOutput& out, unsigned mode);

private:
    // The first bytes of the whole data are stored.
    static void CopyFirst(NOodleInput& input, NOodleOutput& out);
};

}
