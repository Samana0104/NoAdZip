#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packs for Ragnarok Online (grf, gpf), without scrambling
class NGravityWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
