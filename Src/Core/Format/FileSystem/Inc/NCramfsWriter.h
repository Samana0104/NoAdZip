#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Small read-only file systems of Linux devices
class NCramfsWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
