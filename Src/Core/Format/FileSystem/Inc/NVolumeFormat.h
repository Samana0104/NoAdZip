#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

enum class NVolumeKind
{
    EXFAT,
    XFS,
    BTRFS,
    ANDROID_EROFS,
    F2FS,
    JFFS2,
    UBIFS,
    UFS,
    ZFS,
    REFS
};

// The file systems that are read through NVolume
class NVolumeFormat final : public NArchiveFormat
{
public:
    explicit NVolumeFormat(NVolumeKind kind);

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    [[nodiscard]] static std::span<const NVolumeKind> GetKinds();

private:
    NVolumeKind kind;
};

}
