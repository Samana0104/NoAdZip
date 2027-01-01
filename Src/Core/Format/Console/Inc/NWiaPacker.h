#pragma once

#include "NByteSource.h"
#include "NFileWriter.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Writes the discs of the GameCube as WIA or RVZ. Nintendo filled the empty parts of discs with random numbers, and RVZ only
// keeps the seeds of those.
class NWiaPacker final
{
public:
    NWiaPacker() = delete;

    // size: of the disc
    static void Write(NByteSource& disc, quint64 size, bool isRvz, NPackLevel level, NFileWriter& out);
};

}
