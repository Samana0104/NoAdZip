#include "NApfsWriter.h"

#include <QFileInfo>

#include "NApfsLayout.h"
#include "NDiskLayout.h"

namespace NoAdZip
{

QStringList NApfsWriter::GetSuffixes() const
{
    return { QStringLiteral("apfs") };
}

QList<NPackSlot> NApfsWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NApfsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NApfsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = QFileInfo(out.GetPath()).completeBaseName();
    const NApfsLayout volume(job.items, name, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)));
    volume.GetLayout().Write(input, out);
}

}
