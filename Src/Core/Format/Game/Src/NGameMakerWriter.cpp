#include "NGameMakerWriter.h"

#include "NByteBuilder.h"
#include "NIcuWriter.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView SOUNDS{ "GameMaker audiogroup" };
constexpr QLatin1StringView ICU{ "ICU" };

}

QStringList NGameMakerWriter::GetSuffixes() const
{
    return { QStringLiteral("dat") };
}

QList<NPackSlot> NGameMakerWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { KIND, NSlotKind::CHOICE, {}, true, { SOUNDS, ICU }, SOUNDS },
    };
}

void NGameMakerWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 ALIGNMENT = 4;
    constexpr quint64 HEADER_SIZE = 16;
    if(job.values.value(KIND) == ICU)
    {
        NIcuWriter::WriteDat(job, input, out);
        return;
    }
    // The game knows the sounds by their places in the list, and our names start with them.
    QList<NPackItem> files = job.GetFiles();
    std::ranges::sort(files, {}, &NPackItem::path);
    NByteBuilder list;
    list.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size())));
    const quint64 start = HEADER_SIZE + (static_cast<quint64>(files.size()) + 1) * sizeof(quint32);
    NPackLayout data;
    for(const NPackItem& file : files)
    {
        data.Align(ALIGNMENT);
        list.AddLe(NPackField::Fit<quint32>(start + data.GetSize()));
        NByteBuilder size;
        size.AddLe(NPackField::Fit<quint32>(file.size));
        data.AddData(size.GetBytes());
        data.AddFile(file);
    }
    const quint64 partSize = start - HEADER_SIZE + data.GetSize();
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("FORM"));
    header.AddLe(NPackField::Fit<quint32>(partSize + HEADER_SIZE / 2));
    header.AddBytes(QByteArrayLiteral("AUDO"));
    header.AddLe(NPackField::Fit<quint32>(partSize));
    out.Write(header.GetBytes());
    out.Write(list.GetBytes());
    data.Write(input, out);
}

}
