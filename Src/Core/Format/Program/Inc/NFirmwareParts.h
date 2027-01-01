#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace NoAdZip
{

// The names that the parts of UEFI firmware get as files. NFirmwareWriter finds the parts again by them.
class NFirmwareParts final
{
public:
    NFirmwareParts() = delete;

    enum class NSection : quint8
    {
        PACKED = 0x01,
        GUIDED = 0x02,
        PROGRAM = 0x10,
        CODE = 0x11, // that runs at any address
        SHORT_PROGRAM = 0x12,
        DRIVER_NEEDS = 0x13, // what has to be there before
        VERSION = 0x14,
        NAME = 0x15,
        OLD_PROGRAM = 0x16,
        VOLUME = 0x17,
        FREE_FORM = 0x18,
        RAW = 0x19,
        EARLY_NEEDS = 0x1B,
        MANAGEMENT_NEEDS = 0x1C
    };
    enum class NMethod
    {
        STORED,
        EFI,   // as LHA with a window of 8 KiB
        TIANO, // the same with a larger one
        LZMA,
        LZMA_X86,
        BROTLI,
        GZIP,
        CRC // not packed, but with a sum
    };
    // A section that has others in it. They become a folder with this name.
    struct NPacking
    {
        QLatin1StringView name;
        NMethod method;
        QLatin1StringView guid; // empty for the older kind of section
        quint8 number;          // for the older kind
    };
    struct NSuffix
    {
        NSection section;
        QLatin1StringView suffix;
    };
    // A line about a file, a folder in it, or about the volume if the name is VOLUME_ROW
    struct NRow
    {
        QString name;
        QString guid;
        QString type;
        quint64 attributes = 0;
        QStringList parts; // the sections in their order, or facts about the volume
    };

    static constexpr quint8 RAW_FILE = 0x01;
    static constexpr quint8 FREE_FILE = 0x02;
    static constexpr quint8 DRIVER_FILE = 0x07;
    static constexpr quint8 PROGRAM_FILE = 0x09;
    static constexpr quint8 VOLUME_FILE = 0x0B;
    static constexpr quint8 PAD_FILE = 0xF0;

    static constexpr QLatin1StringView TABLE_NAME{ "volume.csv" };
    static constexpr QLatin1StringView VERSION_NAME{ "version.txt" };
    static constexpr QLatin1StringView NAME_NAME{ "name.txt" };
    static constexpr QLatin1StringView VOLUME_ROW{ "." };
    static constexpr QLatin1StringView NAME_PART{ "<name>" };
    static constexpr QLatin1StringView PAD_PART{ "<pad>" };        // with the size behind it
    static constexpr QLatin1StringView ONES_PAD{ ":ff" };          // at the end, if it is not filled with zeros
    static constexpr QLatin1StringView SECTIONS_ROW{ "sections" }; // the type for a folder inside of a file

    // Facts about the volume, with the value behind them
    static constexpr QLatin1StringView SIZE_FACT{ "size=" };
    static constexpr QLatin1StringView BLOCK_FACT{ "block=" };
    static constexpr QLatin1StringView REVISION_FACT{ "revision=" };
    static constexpr QLatin1StringView NAME_FACT{ "name=" };
    static constexpr QLatin1StringView START_FACT{ "start=" };
    static constexpr QLatin1StringView EXTRA_FACT{ "extra=" };

    static constexpr qsizetype GUID_SIZE = 16;
    [[nodiscard]] static QString ToText(const QByteArray& guid);
    // Empty if the text is no GUID
    [[nodiscard]] static QByteArray FromText(const QString& text);

    [[nodiscard]] static std::span<const NPacking> GetPackings();
    [[nodiscard]] static const NPacking* FindPacking(const QString& name);
    [[nodiscard]] static std::span<const NSuffix> GetSuffixes();

    [[nodiscard]] static QString GetTypeName(quint8 type);
    [[nodiscard]] static std::optional<quint8> FindType(const QString& name);

    [[nodiscard]] static QByteArray MakeTable(const QList<NRow>& rows);
    [[nodiscard]] static QList<NRow> ReadTable(const QByteArray& csv);

    // File systems for volumes
    static constexpr QLatin1StringView FILES_2{ "8C8CE578-8A3D-4F1C-9935-896185C32DD3" };
    static constexpr QLatin1StringView FILES_3{ "5473C07A-3DCB-4DCA-BD6F-1E9689E7349A" }; // for files above 16 MB
    [[nodiscard]] static bool IsFileSystem(const QString& guid);
};

}
