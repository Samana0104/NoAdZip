#include "NHfsWriter.h"

#include <QFileInfo>

#include "NDiskLayout.h"
#include "NHfsLayout.h"

namespace NoAdZip
{

QStringList NHfsWriter::GetSuffixes() const
{
    return { QStringLiteral("hfs"), QStringLiteral("hfsx") };
}

QList<NPackSlot> NHfsWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NHfsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NHfsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = QFileInfo(out.GetPath()).completeBaseName();
    const NHfsLayout volume(job.items, name, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)));
    volume.GetLayout().Write(input, out);
}

}
