#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Discs of the Nintendo GameCube: plain images, and packed ones (RVZ, WIA, GCZ, CISO).
// The files on discs of the Wii need a key of the console, which this app does not have.
class NGameCubeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
