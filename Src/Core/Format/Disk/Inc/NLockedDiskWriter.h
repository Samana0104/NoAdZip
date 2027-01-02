#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Encrypted disks for VeraCrypt (hc) and for Linux (luks, version 1), made from an image or from files
class NLockedDiskWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    [[nodiscard]] bool CanEncrypt() const override;
    // Throws ENCRYPTED without a password.
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
