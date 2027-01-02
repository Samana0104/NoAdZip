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
    REFS,
    AMIGA,
    COMMODORE
};

// The file systems that are read through NVolume
class NVolumeFormat final : public NArchiveFormat
{
public:
    explicit NVolumeFormat(NVolumeKind kind);

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // The names that only this file system has
    [[nodiscard]] static QStringList GetOwnSuffixes(NVolumeKind kind);
    [[nodiscard]] static std::span<const NVolumeKind> GetKinds();

private:
    NVolumeKind kind;
};

}
