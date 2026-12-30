#pragma once

#include <QtTypes>

namespace NoAdZip
{

enum class NRarFilterKind
{
    DELTA,
    X86,           // the target addresses of CALL
    X86_WITH_JUMP, // and of JMP
    ARM,
    ITANIUM,
    RGB,  // pictures with 24 bits for each pixel
    AUDIO // sound with 8 bits for each sample
};

// RAR changes parts of the data before packing, so that they pack better. A filter changes one part back.
struct NRarFilter
{
    NRarFilterKind kind = NRarFilterKind::DELTA;
    quint64 start = 0; // in the unpacked file
    quint32 size = 0;
    quint32 channels = 1; // DELTA and AUDIO
    quint32 rowSize = 0;  // RGB, in bytes
    quint32 redPos = 0;   // RGB

    bool hasAddressWrap = false; // X86 in RAR 5: positions start again after 16 MB

    // Throws DAMAGED if the settings make no sense.
    void Apply(std::vector<quint8>& data) const;

private:
    void ApplyDelta(std::vector<quint8>& data) const;
    void ApplyX86(std::vector<quint8>& data) const;
    void ApplyArm(std::vector<quint8>& data) const;
    void ApplyItanium(std::vector<quint8>& data) const;
    void ApplyRgb(std::vector<quint8>& data) const;
    void ApplyAudio(std::vector<quint8>& data) const;
};

}
