#include "NEaPackWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

QStringList NEaPackWriter::GetSuffixes() const
{
    return { QStringLiteral("big") };
}

QList<NPackSlot> NEaPackWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NEaPackWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NEaPackWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 HEAD_SIZE = 16;
    constexpr quint64 PLACE_SIZE = 8;
    const QList<NPackItem> files = job.GetFiles();
    quint64 start = HEAD_SIZE;
    std::vector<QByteArray> names;
    for(const NPackItem& file : files)
    {
        const QByteArray& name = names.emplace_back(NPackField::GetPath(file, '\\') + '\0');
        start += PLACE_SIZE + static_cast<quint64>(name.size());
    }
    NByteBuilder list;
    NPackLayout data;
    for(size_t index = 0; index < names.size(); index++)
    {
        const NPackItem& file = files[static_cast<qsizetype>(index)];
        list.AddBe(NPackField::Fit<quint32>(start + data.GetSize()));
        list.AddBe(NPackField::Fit<quint32>(file.size));
        list.AddBytes(names[index]);
        data.AddFile(file);
    }
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("BIGF"));
    head.AddLe(NPackField::Fit<quint32>(start + data.GetSize()));
    head.AddBe(static_cast<quint32>(files.size()));
    head.AddBe(static_cast<quint32>(start));
    out.Write(head.GetBytes());
    out.Write(list.GetBytes());
    data.Write(input, out);
}

}
