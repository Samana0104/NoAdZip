#include "NVolumeFormat.h"

#include "NAmigaVolume.h"
#include "NBtrfsVolume.h"
#include "NCommodoreVolume.h"
#include "NErofsVolume.h"
#include "NExfatVolume.h"
#include "NF2fsVolume.h"
#include "NJffs2Volume.h"
#include "NRefsVolume.h"
#include "NUbifsVolume.h"
#include "NUfsVolume.h"
#include "NVolumeReader.h"
#include "NXfsVolume.h"
#include "NZfsVolume.h"

namespace NoAdZip
{

namespace
{

struct NKind
{
    NVolumeKind kind;
    QLatin1String suffixes; // with spaces between them
    bool (*isMatch)(const NFileReader& file);
    NVolumePtr (*open)(const NFileReaderPtr& file);
};

template <typename VOLUME>
[[nodiscard]] NVolumePtr OpenVolume(const NFileReaderPtr& file)
{
    NVolumePtr volume = std::make_unique<VOLUME>(file);
    return volume;
}

template <typename VOLUME>
[[nodiscard]] constexpr NKind MakeKind(NVolumeKind kind, QLatin1String suffixes)
{
    return { kind, suffixes, &VOLUME::IsMatch, &OpenVolume<VOLUME> };
}

const std::array KINDS{
    MakeKind<NExfatVolume>(NVolumeKind::EXFAT, QLatin1String("exfat")),
    MakeKind<NXfsVolume>(NVolumeKind::XFS, QLatin1String("xfs")),
    MakeKind<NBtrfsVolume>(NVolumeKind::BTRFS, QLatin1String("btrfs")),
    MakeKind<NErofsVolume>(NVolumeKind::ANDROID_EROFS, QLatin1String("erofs")),
    MakeKind<NF2fsVolume>(NVolumeKind::F2FS, QLatin1String("f2fs")),
    MakeKind<NJffs2Volume>(NVolumeKind::JFFS2, QLatin1String("jffs2")),
    MakeKind<NUbifsVolume>(NVolumeKind::UBIFS, QLatin1String("ubifs")),
    MakeKind<NUfsVolume>(NVolumeKind::UFS, QLatin1String("ufs")),
    MakeKind<NZfsVolume>(NVolumeKind::ZFS, QLatin1String("zfs")),
    MakeKind<NRefsVolume>(NVolumeKind::REFS, QLatin1String("refs")),
    MakeKind<NAmigaVolume>(NVolumeKind::AMIGA, QLatin1String("adf hdf")),
    MakeKind<NCommodoreVolume>(NVolumeKind::COMMODORE, QLatin1String("d64 d71 d81")),
};

[[nodiscard]] const NKind& FindKind(NVolumeKind kind)
{
    return *std::ranges::find(KINDS, kind, &NKind::kind);
}

}

NVolumeFormat::NVolumeFormat(NVolumeKind kind)
    : kind(kind)
{
}

QStringList NVolumeFormat::GetSuffixes() const
{
    const QStringList suffixes = GetOwnSuffixes(this->kind) + QStringList{ QStringLiteral("img"), QStringLiteral("raw") };
    return suffixes;
}

QStringList NVolumeFormat::GetOwnSuffixes(const NVolumeKind kind)
{
    const QStringList suffixes = QString(FindKind(kind).suffixes).split(QLatin1Char(' '));
    return suffixes;
}

bool NVolumeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindKind(this->kind).isMatch(file);
    return isMatch;
}

NArchiveReaderPtr NVolumeFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = std::make_unique<NVolumeReader>(FindKind(this->kind).open(file));
    return reader;
}

std::span<const NVolumeKind> NVolumeFormat::GetKinds()
{
    static const std::vector<NVolumeKind> ALL = []
    {
        std::vector<NVolumeKind> kinds;
        for(const NKind& item : KINDS)
        {
            kinds.push_back(item.kind);
        }
        return kinds;
    }();
    return ALL;
}

}
