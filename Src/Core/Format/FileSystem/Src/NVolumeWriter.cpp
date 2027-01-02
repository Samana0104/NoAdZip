#include "NVolumeWriter.h"

#include "NAmigaLayout.h"
#include "NBtrfsBuilder.h"
#include "NCommodoreBuilder.h"
#include "NDiskLayout.h"
#include "NErofsBuilder.h"
#include "NExfatLayout.h"
#include "NF2fsLayout.h"
#include "NFlashLayout.h"
#include "NJffs2Builder.h"
#include "NUbifsBuilder.h"
#include "NUfsLayout.h"
#include "NXfsLayout.h"
#include "NZfsBuilder.h"

namespace NoAdZip
{

namespace
{

struct NKind
{
    NVolumeKind kind;
    enum class NExtra
    {
        NONE,
        SIZE, // the user can make the volume larger than its files
        ERASE_SIZE,
        FLASH // the erase size, the page size, and how large the volume can get
    } extra;
    void (*write)(const NPackJob& job, const NPackInput& input, NFileWriter& out);
    QStringList (*getMethods)() = nullptr; // the ways to pack, if there are several
};

// For volumes whose content is known before the files are read
template <typename LAYOUT>
void WriteLayout(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    const LAYOUT volume(job.items, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)));
    volume.GetLayout().Write(input, out);
}

// For volumes that are packed, or that need sums of the files
template <typename BUILDER>
void WriteBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    BUILDER(job, input, out).Write();
}

constexpr std::array KINDS{
    NKind{ NVolumeKind::EXFAT, NKind::NExtra::SIZE, &WriteLayout<NExfatLayout> },
    NKind{ NVolumeKind::XFS, NKind::NExtra::SIZE, &WriteLayout<NXfsLayout> },
    NKind{ NVolumeKind::BTRFS, NKind::NExtra::SIZE, &WriteBuilder<NBtrfsBuilder>, &NBtrfsBuilder::GetMethods },
    NKind{ NVolumeKind::ANDROID_EROFS, NKind::NExtra::NONE, &WriteBuilder<NErofsBuilder>, &NErofsBuilder::GetMethods },
    NKind{ NVolumeKind::F2FS, NKind::NExtra::SIZE, &WriteLayout<NF2fsLayout> },
    NKind{ NVolumeKind::JFFS2, NKind::NExtra::ERASE_SIZE, &WriteBuilder<NJffs2Builder>, &NJffs2Builder::GetMethods },
    NKind{ NVolumeKind::UBIFS, NKind::NExtra::FLASH, &NUbifsBuilder::WriteImage, &NUbifsBuilder::GetMethods },
    NKind{ NVolumeKind::ZFS, NKind::NExtra::SIZE, &WriteBuilder<NZfsBuilder>, &NZfsBuilder::GetMethods },
    NKind{ NVolumeKind::UFS, NKind::NExtra::SIZE, &WriteLayout<NUfsLayout> },
    NKind{ NVolumeKind::AMIGA, NKind::NExtra::SIZE, &WriteLayout<NAmigaLayout> },
    NKind{ NVolumeKind::COMMODORE, NKind::NExtra::NONE, &WriteBuilder<NCommodoreBuilder> },
};

[[nodiscard]] const NKind& FindKind(NVolumeKind kind)
{
    return *std::ranges::find(KINDS, kind, &NKind::kind);
}

}

NVolumeWriter::NVolumeWriter(NVolumeKind kind)
    : kind(kind)
{
}

QStringList NVolumeWriter::GetSuffixes() const
{
    const QStringList suffixes = NVolumeFormat::GetOwnSuffixes(this->kind);
    return suffixes;
}

QList<NPackSlot> NVolumeWriter::GetSlots(const QString& suffix) const
{
    const NKind& item = FindKind(this->kind);
    QList<NPackSlot> places = item.extra == NKind::NExtra::SIZE || item.extra == NKind::NExtra::FLASH ? NDiskLayout::GetSlots() : NArchiveWriter::GetSlots(suffix);
    if(item.extra == NKind::NExtra::ERASE_SIZE || item.extra == NKind::NExtra::FLASH)
    {
        places.push_back(NFlashLayout::GetEraseSlot());
    }
    if(item.extra == NKind::NExtra::FLASH)
    {
        places.push_back(NFlashLayout::GetPageSlot());
    }
    if(item.getMethods)
    {
        const QStringList methods = item.getMethods();
        places.push_back({ QStringLiteral("method"), NSlotKind::CHOICE, {}, false, methods, methods.first() });
    }
    return places;
}

bool NVolumeWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NVolumeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    FindKind(this->kind).write(job, input, out);
}

std::span<const NVolumeKind> NVolumeWriter::GetKinds()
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
