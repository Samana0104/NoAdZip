#pragma once

#include "NArchiveWriter.h"
#include "NVolumeFormat.h"

namespace NoAdZip
{

// Makes the file systems that NVolumeFormat reads
class NVolumeWriter final : public NArchiveWriter
{
public:
    explicit NVolumeWriter(NVolumeKind kind);

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    [[nodiscard]] static std::span<const NVolumeKind> GetKinds();

private:
    NVolumeKind kind;
};

}
