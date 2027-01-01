#include "NFirmwareParts.h"

#include <QUuid>

#include "NCsvReader.h"

namespace NoAdZip
{

namespace
{

using NPacking = NFirmwareParts::NPacking;
using NMethod = NFirmwareParts::NMethod;
using NSection = NFirmwareParts::NSection;
using NSuffix = NFirmwareParts::NSuffix;

constexpr quint8 NOT_PACKED = 0;
constexpr quint8 STANDARD = 1;
constexpr quint8 CUSTOM = 2;

constexpr std::array PACKINGS{
    NPacking{ QLatin1StringView("lzma"), NMethod::LZMA, QLatin1StringView("EE4E5898-3914-4259-9D6E-DC7BD79403CF"), 0 },
    NPacking{ QLatin1StringView("lzma-x86"), NMethod::LZMA_X86, QLatin1StringView("D42AE6BD-1352-4BFB-909A-CA72A6EAE889"), 0 },
    NPacking{ QLatin1StringView("lzma-hp"), NMethod::LZMA, QLatin1StringView("0ED85E23-F253-413F-A03C-901987B04397"), 0 },
    NPacking{ QLatin1StringView("tiano"), NMethod::TIANO, QLatin1StringView("A31280AD-481E-41B6-95E8-127F4C984779"), 0 },
    NPacking{ QLatin1StringView("brotli"), NMethod::BROTLI, QLatin1StringView("3D532050-5CDA-4FD0-879E-0F7F630D5AFB"), 0 },
    NPacking{ QLatin1StringView("gzip"), NMethod::GZIP, QLatin1StringView("1D301FE9-BE79-4353-91C2-D23BC959AE0C"), 0 },
    NPacking{ QLatin1StringView("crc32"), NMethod::CRC, QLatin1StringView("FC1BCDB0-7D31-49AA-936A-A4600D9DD083"), 0 },
    NPacking{ QLatin1StringView("efi"), NMethod::EFI, {}, STANDARD },
    NPacking{ QLatin1StringView("efi-large"), NMethod::TIANO, {}, STANDARD },
    NPacking{ QLatin1StringView("efi-lzma"), NMethod::LZMA, {}, CUSTOM },
    NPacking{ QLatin1StringView("plain"), NMethod::STORED, {}, NOT_PACKED },
};

constexpr std::array SUFFIXES{
    NSuffix{ NSection::PROGRAM, QLatin1StringView(".efi") },
    NSuffix{ NSection::SHORT_PROGRAM, QLatin1StringView(".te") },
    NSuffix{ NSection::CODE, QLatin1StringView(".pic") },
    NSuffix{ NSection::OLD_PROGRAM, QLatin1StringView(".com16") },
    NSuffix{ NSection::DRIVER_NEEDS, QLatin1StringView(".dxe.depex") },
    NSuffix{ NSection::EARLY_NEEDS, QLatin1StringView(".pei.depex") },
    NSuffix{ NSection::MANAGEMENT_NEEDS, QLatin1StringView(".mm.depex") },
    NSuffix{ NSection::FREE_FORM, QLatin1StringView(".freeform") },
};

struct NType
{
    quint8 type;
    QLatin1StringView name;
};

constexpr std::array TYPES{
    NType{ NFirmwareParts::RAW_FILE, QLatin1StringView("raw") },
    NType{ NFirmwareParts::FREE_FILE, QLatin1StringView("freeform") },
    NType{ 0x03, QLatin1StringView("sec") },
    NType{ 0x04, QLatin1StringView("pei-core") },
    NType{ 0x05, QLatin1StringView("dxe-core") },
    NType{ 0x06, QLatin1StringView("peim") },
    NType{ NFirmwareParts::DRIVER_FILE, QLatin1StringView("driver") },
    NType{ 0x08, QLatin1StringView("peim-driver") },
    NType{ NFirmwareParts::PROGRAM_FILE, QLatin1StringView("application") },
    NType{ 0x0A, QLatin1StringView("mm") },
    NType{ NFirmwareParts::VOLUME_FILE, QLatin1StringView("volume") },
    NType{ 0x0C, QLatin1StringView("mm-driver") },
    NType{ 0x0D, QLatin1StringView("mm-core") },
    NType{ 0x0E, QLatin1StringView("mm-standalone") },
    NType{ 0x0F, QLatin1StringView("mm-core-standalone") },
};

constexpr int HEX = 16;

[[nodiscard]] QString Quote(QString text)
{
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

// The three numbers at the start of a GUID are stored with the lowest byte first.
[[nodiscard]] QByteArray SwapNumbers(QByteArray guid)
{
    constexpr qsizetype SECOND = 4;
    constexpr qsizetype THIRD = 6;
    constexpr qsizetype REST = 8;
    std::reverse(guid.begin(), guid.begin() + SECOND);
    std::reverse(guid.begin() + SECOND, guid.begin() + THIRD);
    std::reverse(guid.begin() + THIRD, guid.begin() + REST);
    return guid;
}

}

QString NFirmwareParts::ToText(const QByteArray& guid)
{
    const QUuid id = guid.size() == GUID_SIZE ? QUuid::fromRfc4122(SwapNumbers(guid)) : QUuid();
    const QString text = id.toString(QUuid::WithoutBraces).toUpper();
    return text;
}

QByteArray NFirmwareParts::FromText(const QString& text)
{
    constexpr qsizetype TEXT_SIZE = 36;
    const QUuid id = text.size() == TEXT_SIZE ? QUuid::fromString(text) : QUuid();
    QByteArray guid;
    if(!id.isNull())
    {
        guid = SwapNumbers(id.toRfc4122());
    }
    return guid;
}

std::span<const NPacking> NFirmwareParts::GetPackings()
{
    return PACKINGS;
}

const NPacking* NFirmwareParts::FindPacking(const QString& name)
{
    const auto found = std::ranges::find(PACKINGS, name, &NPacking::name);
    return found == PACKINGS.end() ? nullptr : &*found;
}

std::span<const NSuffix> NFirmwareParts::GetSuffixes()
{
    return SUFFIXES;
}

QString NFirmwareParts::GetTypeName(quint8 type)
{
    const auto found = std::ranges::find(TYPES, type, &NType::type);
    return found == TYPES.end() ? QStringLiteral("0x%1").arg(type, 2, HEX, QLatin1Char('0')) : QString(found->name);
}

std::optional<quint8> NFirmwareParts::FindType(const QString& name)
{
    const auto found = std::ranges::find(TYPES, name, &NType::name);
    bool isNumber = false;
    const ushort number = name.toUShort(&isNumber, 0);
    std::optional<quint8> type;
    if(found != TYPES.end())
    {
        type = found->type;
    }
    else if(isNumber && number <= std::numeric_limits<quint8>::max())
    {
        type = static_cast<quint8>(number);
    }
    return type;
}

QByteArray NFirmwareParts::MakeTable(const QList<NRow>& rows)
{
    QString csv = QStringLiteral("\uFEFFname,guid,type,attributes,parts\n");
    for(const NRow& row : rows)
    {
        csv += Quote(row.name) + QLatin1Char(',') + row.guid + QLatin1Char(',') + row.type + QStringLiteral(",0x") + QString::number(row.attributes, HEX) + QLatin1Char(',') + Quote(row.parts.join(QLatin1Char('|'))) + QLatin1Char('\n');
    }
    return csv.toUtf8();
}

QList<NFirmwareParts::NRow> NFirmwareParts::ReadTable(const QByteArray& csv)
{
    constexpr qsizetype NAME = 0;
    constexpr qsizetype GUID = 1;
    constexpr qsizetype TYPE = 2;
    constexpr qsizetype ATTRIBUTES = 3;
    constexpr qsizetype PARTS = 4;
    QString text = QString::fromUtf8(csv);
    if(text.startsWith(QChar(QChar::ByteOrderMark)))
    {
        text.remove(0, 1);
    }
    QList<NRow> rows;
    bool isFirst = true;
    for(const QStringList& columns : NCsvReader::Parse(text))
    {
        if(!std::exchange(isFirst, false) && !columns.value(NAME).isEmpty())
        {
            rows.push_back({ columns.value(NAME), columns.value(GUID).trimmed(), columns.value(TYPE).trimmed(), columns.value(ATTRIBUTES).trimmed().toULongLong(nullptr, 0), columns.value(PARTS).split(QLatin1Char('|'), Qt::SkipEmptyParts) });
        }
    }
    return rows;
}

bool NFirmwareParts::IsFileSystem(const QString& guid)
{
    // The first version, two newer ones, and those of Apple, Sony, and Intel, which are the same inside
    constexpr std::array KNOWN{
        QLatin1StringView("7A9354D9-0468-444A-81CE-0BF617D890DF"),
        FILES_2,
        FILES_3,
        QLatin1StringView("04ADEEAD-61FF-4D31-B6BA-64F8BF901F5A"),
        QLatin1StringView("BD001B8C-6A71-487B-A14F-0C2A2DCF7A5D"),
        QLatin1StringView("4F494156-AED6-4D64-A537-B8A5557BCEEC"),
        QLatin1StringView("AD3FFFFF-D28B-44C4-9F13-9EA98A97F9F0"),
        QLatin1StringView("D6A1CD70-4B33-4994-A6EA-375F2CCC5437"),
    };
    const bool isKnown = std::ranges::find(KNOWN, guid) != KNOWN.end();
    return isKnown;
}

}
