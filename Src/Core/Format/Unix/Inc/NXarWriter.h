#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// xar archives, which macOS uses for its installers (pkg)
class NXarWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
