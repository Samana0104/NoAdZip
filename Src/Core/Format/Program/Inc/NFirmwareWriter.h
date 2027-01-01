#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// UEFI firmware from programs and files, or from the folders of firmware that was taken apart. An update (cap) holds the same.
class NFirmwareWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
