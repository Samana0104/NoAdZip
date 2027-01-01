#include "NFatWriter.h"

#include "NDiskLayout.h"

namespace NoAdZip
{

QStringList NFatWriter::GetSuffixes() const
{
    return { QStringLiteral("img"), QStringLiteral("ima"), QStringLiteral("vfd"), QStringLiteral("st"), QStringLiteral("raw"), QStringLiteral("mbr"), QStringLiteral("gpt"), QStringLiteral("wic") };
}

QList<NPackSlot> NFatWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NFatWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NFatWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    static const QHash<QString, NDiskTable> TABLES{
        { QStringLiteral("raw"), NDiskTable::MBR },
        { QStringLiteral("mbr"), NDiskTable::MBR },
        { QStringLiteral("gpt"), NDiskTable::GPT },
        { QStringLiteral("wic"), NDiskTable::GPT },
    };
    const NDiskTable table = TABLES.value(job.suffix, NDiskTable::NONE);
    const NPackLayout disk = NDiskLayout::Make(job, table, table == NDiskTable::NONE);
    disk.Write(input, out);
}

}
