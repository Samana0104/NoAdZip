#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packages for the Nintendo Switch (nsp). Cards need a signature of the maker, so they cannot be made.
class NSwitchWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
