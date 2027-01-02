#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Sounds of games that use FMOD: lists of sounds (fsb), also several in one file as in Unity (resource), and banks (bank). They can be
// encrypted with a password.
class NFmodFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
