#include "NNtfsWriter.h"

#include <QFileInfo>

#include "NDiskLayout.h"
#include "NNtfsLayout.h"

namespace NoAdZip
{

QStringList NNtfsWriter::GetSuffixes() const
{
    return { QStringLiteral("ntfs") };
}

QList<NPackSlot> NNtfsWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NNtfsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NNtfsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = QFileInfo(out.GetPath()).completeBaseName();
    const NNtfsLayout volume(job.items, name, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)));
    volume.GetLayout().Write(input, out);
}

}
