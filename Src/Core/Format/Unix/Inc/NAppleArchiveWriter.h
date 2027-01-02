#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Apple Archives (.yaa). macOS also calls them .aar, like the libraries of Android.
class NAppleArchiveWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
