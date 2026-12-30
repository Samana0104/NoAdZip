#pragma once

#include "NArchiveError.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

enum class NAceModeKind : quint8
{
    LZ77 = 0,
    DELTA = 1,   // LZ77 of differences
    PROGRAM = 2, // LZ77 with changed jumps
    SOUND_8 = 3,
    SOUND_16 = 4,
    SOUND_32A = 5,
    SOUND_32B = 6,
    PICTURE = 7
};

// ACE 2 can change how it packs in the middle of a file.
struct NAceMode
{
    NAceModeKind kind = NAceModeKind::LZ77;
    quint32 deltaPlanes = 0;
    quint32 deltaSize = 0;
    bool hasWideCalls = false;

    [[nodiscard]] static NAceMode Read(NMsbBitReader& reader)
    {
        constexpr quint32 MAX_KIND = static_cast<quint32>(NAceModeKind::PICTURE);
        reader.Fill();
        const quint32 kind = reader.Take(8);
        if(kind > MAX_KIND)
        {
            ThrowDamaged();
        }
        NAceMode mode;
        mode.kind = static_cast<NAceModeKind>(kind);
        if(mode.kind == NAceModeKind::DELTA)
        {
            mode.deltaPlanes = reader.Take(8);
            mode.deltaSize = reader.Take(17);
        }
        else if(mode.kind == NAceModeKind::PROGRAM)
        {
            mode.hasWideCalls = reader.Take(8) != 0;
        }
        return mode;
    }

    [[nodiscard]] bool IsSound() const
    {
        return this->kind >= NAceModeKind::SOUND_8 && this->kind <= NAceModeKind::SOUND_32B;
    }
};

}
