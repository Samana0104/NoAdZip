#include "NParamWriter.h"

#include "NParamTable.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView TABLE{ "tables" };

}

QStringList NParamWriter::GetSuffixes() const
{
    return { QStringLiteral("sfo") };
}

QList<NPackSlot> NParamWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { TABLE, NSlotKind::ONE_FILE, { QStringLiteral("*.csv") }, true, {}, {} } };
}

bool NParamWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NParamWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 MAX_SIZE = 16 * 1024 * 1024;
    const QByteArray file = NParamTable::FromCsv(input.Read(job.GetFile(TABLE), MAX_SIZE)).MakeFile();
    out.Write(reinterpret_cast<const quint8*>(file.constData()), static_cast<size_t>(file.size()));
}

}
