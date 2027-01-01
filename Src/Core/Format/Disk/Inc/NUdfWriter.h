#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Disc images with UDF, as on DVDs. Files can be larger than 4 GB, and names can have any letters.
class NUdfWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
