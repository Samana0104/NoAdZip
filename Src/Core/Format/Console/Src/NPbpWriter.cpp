#include "NPbpWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"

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
    constexpr quint32 MAGIC = 0x46535000;
    constexpr quint32 VERSION = 0x101;
    constexpr quint32 HEADER_SIZE = 20;
    constexpr quint32 ITEM_SIZE = 16;
    constexpr quint16 IS_TEXT = 0x0204;
    constexpr quint16 IS_NUMBER = 0x0404;
    constexpr size_t ALIGNMENT = 4;
    constexpr qsizetype MAX_TITLE_SIZE = 127;
    constexpr quint32 ALL_REGIONS = 0x8000;
    struct NField
    {
        QByteArray name;
        QByteArray text;
        quint32 number;
    };
    const std::array fields{
        NField{ "BOOTABLE", {}, 1 }, NField{ "CATEGORY", "MG", 0 }, NField{ "DISC_ID", "UCJS10041", 0 }, NField{ "DISC_VERSION", "1.00", 0 },
        NField{ "PARENTAL_LEVEL", {}, 1 }, NField{ "PSP_SYSTEM_VER", "1.00", 0 }, NField{ "REGION", {}, ALL_REGIONS }, NField{ "TITLE", title.toUtf8().left(MAX_TITLE_SIZE), 0 }
    };
    NByteBuilder items;
    NByteBuilder names;
    NByteBuilder values;
    for(const NField& field : fields)
    {
        const bool isText = !field.text.isEmpty();
        const quint32 size = isText ? static_cast<quint32>(field.text.size() + 1) : static_cast<quint32>(sizeof(quint32));
        const quint32 start = static_cast<quint32>(values.GetBytes().size());
        items.AddLe(static_cast<quint16>(names.GetBytes().size()));
        items.AddLe(isText ? IS_TEXT : IS_NUMBER);
        names.AddBytes(field.name);
        names.AddU8(0);
        if(isText)
        {
            values.AddBytes(field.text);
            values.AddU8(0);
        }
        else
        {
            values.AddLe(field.number);
        }
        values.Pad(ALIGNMENT);
        items.AddLe(size);
        items.AddLe(static_cast<quint32>(values.GetBytes().size()) - start);
        items.AddLe(start);
    }
    names.Pad(ALIGNMENT);
    const quint32 namesStart = HEADER_SIZE + static_cast<quint32>(fields.size()) * ITEM_SIZE;
    NByteBuilder info;
    info.AddLe(MAGIC);
    info.AddLe(VERSION);
    info.AddLe(namesStart);
    info.AddLe(namesStart + static_cast<quint32>(names.GetBytes().size()));
    info.AddLe(static_cast<quint32>(fields.size()));
    info.AddBytes(items.GetBytes());
    info.AddBytes(names.GetBytes());
    info.AddBytes(values.GetBytes());
    const std::vector<quint8>& bytes = info.GetBytes();
    return NPackItem::Make(QStringLiteral("PARAM.SFO"), QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())));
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
