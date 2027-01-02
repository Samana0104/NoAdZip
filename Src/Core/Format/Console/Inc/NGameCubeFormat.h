#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Discs of the Nintendo GameCube and the Wii: plain images, and packed ones (RVZ, WIA, GCZ, CISO).
// Most images of the Wii need a key of the console, which the user has to give (NWiiDisc).
class NGameCubeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
