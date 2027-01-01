#include "NExtWriter.h"

#include "NDiskLayout.h"
#include "NExtLayout.h"

namespace NoAdZip
{

QStringList NExtWriter::GetSuffixes() const
{
    return { QStringLiteral("ext"), QStringLiteral("ext2"), QStringLiteral("ext3"), QStringLiteral("ext4") };
}

QList<NPackSlot> NExtWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NExtWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NExtWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NExtLayout(job.items, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT))).Write(input, out);
}

}
