#include "NFirmwareWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NFirmwareBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView METHOD_SLOT("method");
constexpr QLatin1StringView UPDATE("cap");

}

QStringList NFirmwareWriter::GetSuffixes() const
{
    return { QStringLiteral("fd"), QStringLiteral("fv"), UPDATE };
}

QList<NPackSlot> NFirmwareWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QStringList methods{ QStringLiteral("none"), QStringLiteral("lzma"), QStringLiteral("tiano"), QStringLiteral("efi") };
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { METHOD_SLOT, NSlotKind::CHOICE, {}, false, methods, methods.first() },
    };
}

bool NFirmwareWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NFirmwareWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    for(const NPackItem& item : job.items)
    {
        if(item.IsLink())
        {
            ThrowUnsupported(item.path);
        }
    }
    const NPackTree tree(job.items);
    const NFirmwareBuilder builder(input, job.level);
    QByteArray image = builder.MakeImage(tree.GetRoot());
    const NFirmwareParts::NPacking* const packing = NFirmwareParts::FindPacking(job.values.value(METHOD_SLOT));
    if(packing)
    {
        image = builder.WrapImage(image, *packing);
    }
    if(job.suffix == UPDATE)
    {
        constexpr quint32 HEADER_SIZE = 80;
        constexpr size_t BODY_FIELD = 52; // the place of the field for where the data starts
        constexpr quint32 STAYS_AFTER_RESTART = 0x10000;
        NByteBuilder header;
        header.AddBytes(NFirmwareParts::FromText(QStringLiteral("3B6686BD-0D76-4030-B70E-B5519E2FC5A0")));
        header.AddLe(HEADER_SIZE);
        header.AddLe(STAYS_AFTER_RESTART);
        header.AddLe(HEADER_SIZE + static_cast<quint32>(image.size()));
        header.Pad(BODY_FIELD);
        header.AddLe(HEADER_SIZE);
        header.Pad(HEADER_SIZE);
        out.Write(header.GetBytes());
    }
    out.Write(std::span(reinterpret_cast<const quint8*>(image.constData()), static_cast<size_t>(image.size())));
}

}
