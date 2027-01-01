#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Documents, apps and others that are zip files with certain files inside. An unpacked one can be put together again.
class NPackageWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // For formats that can also be made from something else. True if the files are those of an unpacked package.
    [[nodiscard]] static bool IsPackage(const QList<NPackItem>& items);
    static void WritePackage(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
