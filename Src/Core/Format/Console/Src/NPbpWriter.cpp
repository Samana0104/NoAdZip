#include "NPbpWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NParamTable.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView TITLE{ "title" };

struct NPart
{
    const char* slot;
    const char* name;
};

constexpr std::array PARTS{
    NPart{ "gameInfo", "PARAM.SFO" }, NPart{ "icon", "ICON0.PNG" }, NPart{ "iconVideo", "ICON1.PMF" }, NPart{ "overlayImage", "PIC0.PNG" },
    NPart{ "background", "PIC1.PNG" }, NPart{ "music", "SND0.AT3" }, NPart{ "program", "DATA.PSP" }, NPart{ "gameData", "DATA.PSAR" }
};

// What the menu of the console shows, as programs that are not from the shop have it
[[nodiscard]] NPackItem MakeInfo(const QString& title)
{
    constexpr qsizetype MAX_TITLE_SIZE = 127;
    constexpr quint32 ALL_REGIONS = 0x8000;
    using NKind = NParamTable::NKind;
    const NParamTable table({ { "BOOTABLE", NKind::NUMBER, {}, 1, 0 },
                              { "CATEGORY", NKind::TEXT, "MG", 0, 0 },
                              { "DISC_ID", NKind::TEXT, "UCJS10041", 0, 0 },
                              { "DISC_VERSION", NKind::TEXT, "1.00", 0, 0 },
                              { "PARENTAL_LEVEL", NKind::NUMBER, {}, 1, 0 },
                              { "PSP_SYSTEM_VER", NKind::TEXT, "1.00", 0, 0 },
                              { "REGION", NKind::NUMBER, {}, ALL_REGIONS, 0 },
                              { "TITLE", NKind::TEXT, title.toUtf8().left(MAX_TITLE_SIZE), 0, 0 } });
    const NPackItem info = NPackItem::Make(QStringLiteral("PARAM.SFO"), table.MakeFile());
    return info;
}

}

QStringList NPbpWriter::GetSuffixes() const
{
    return { QStringLiteral("pbp") };
}

QList<NPackSlot> NPbpWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places;
    for(const NPart& part : PARTS)
    {
        places.push_back({ QLatin1StringView(part.slot), NSlotKind::ONE_FILE, { QLatin1StringView(part.name) }, false, {}, {} });
    }
    places.push_back({ TITLE, NSlotKind::ONE_TEXT, {}, false, {}, QStringLiteral("PSP") }); // if there is no PARAM.SFO
    return places;
}

bool NPbpWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NPbpWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 0x10000;
    constexpr quint64 HEADER_SIZE = 40;
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("\0PBP"));
    header.AddLe(VERSION);
    NPackLayout data;
    for(const NPart& part : PARTS)
    {
        header.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + data.GetSize()));
        const NPackItem* const file = job.FindFile(QLatin1StringView(part.slot));
        if(file)
        {
            data.AddFile(*file);
        }
        else if(&part == &PARTS.front())
        {
            data.AddFile(MakeInfo(job.values.value(TITLE)));
        }
    }
    out.Write(header.GetBytes());
    data.Write(input, out);
}

}
