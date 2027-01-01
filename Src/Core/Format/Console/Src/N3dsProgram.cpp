#include "N3dsProgram.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NNintendoBlock.h"
#include "NPackField.h"
#include "NRomFsBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView HEADER{ "cartridgeHeader" };
constexpr QLatin1StringView EXTENDED_HEADER{ "extendedHeader" };
constexpr QLatin1StringView LIBRARIES{ "libraries" };
constexpr QLatin1StringView LOGO{ "logo" };
constexpr QLatin1StringView PROGRAM{ "program" };
constexpr QLatin1StringView ICON{ "icon" };
constexpr QLatin1StringView BANNER{ "banner" };
constexpr QLatin1StringView GAME_CODE{ "gameCode" };
constexpr QLatin1StringView FILES_FOLDER{ "romfs" };
constexpr quint64 HEADER_SIZE = N3dsProgram::UNIT;
constexpr quint64 EXTENDED_SIZE = 0x800;
constexpr quint64 MAX_PART_SIZE = 128 * 1024 * 1024; // more than the memory of the console

// Which name stands for which part
struct NPartName
{
    QLatin1StringView slot;
    QLatin1StringView file;
    std::optional<NPackItem> N3dsProgram::NParts::* part;
};
constexpr std::array PART_NAMES{
    NPartName{ HEADER, QLatin1StringView("header.bin"), &N3dsProgram::NParts::header },
    NPartName{ EXTENDED_HEADER, QLatin1StringView("extended-header.bin"), &N3dsProgram::NParts::extendedHeader },
    NPartName{ PROGRAM, QLatin1StringView("code.bin"), &N3dsProgram::NParts::program },
    NPartName{ ICON, QLatin1StringView("icon.bin"), &N3dsProgram::NParts::icon },
    NPartName{ BANNER, QLatin1StringView("banner.bin"), &N3dsProgram::NParts::banner },
    NPartName{ LOGO, QLatin1StringView("logo.bin"), &N3dsProgram::NParts::logo },
    NPartName{ LIBRARIES, QLatin1StringView("plain.txt"), &N3dsProgram::NParts::libraries },
};

[[nodiscard]] QByteArray HashBytes(const QByteArray& data)
{
    const QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    return hash;
}

[[nodiscard]] QByteArray ReadPart(const std::optional<NPackItem>& part, const NPackInput& input)
{
    const QByteArray data = part ? input.Read(*part, MAX_PART_SIZE) : QByteArray();
    return data;
}

[[nodiscard]] bool IsPacked(const QByteArray& program)
{
    const qsizetype footerSize = std::min<qsizetype>(program.size(), NNintendoBlock::FOOTER_SIZE);
    const QByteArray footer = program.last(footerSize);
    const bool isPacked = NNintendoBlock::GetBackwardSize({ reinterpret_cast<const quint8*>(footer.constData()), static_cast<size_t>(footer.size()) }, static_cast<size_t>(program.size())).has_value();
    return isPacked;
}

// The code, the banner, and the icon (ExeFS)
[[nodiscard]] QByteArray MakePrograms(const std::vector<std::pair<QByteArray, QByteArray>>& parts)
{
    constexpr qsizetype NAME_SIZE = 8;
    constexpr qsizetype ITEM_SIZE = 16;
    constexpr qsizetype HASH_SIZE = 32;
    QByteArray data;
    QByteArray head(static_cast<qsizetype>(HEADER_SIZE), '\0');
    for(size_t index = 0; index < parts.size(); index++)
    {
        const auto& [name, part] = parts[index];
        char* const item = head.data() + static_cast<qsizetype>(index) * ITEM_SIZE;
        std::ranges::copy(name, item);
        qToLittleEndian(static_cast<quint32>(data.size()), item + NAME_SIZE);
        qToLittleEndian(static_cast<quint32>(part.size()), item + NAME_SIZE + 4);
        // The hashes start at the end of the header.
        std::ranges::copy(HashBytes(part), head.end() - static_cast<qsizetype>(index + 1) * HASH_SIZE);
        data += part;
        const qsizetype unit = static_cast<qsizetype>(N3dsProgram::UNIT);
        data.resize((data.size() + unit - 1) / unit * unit, '\0');
    }
    return head + data;
}

// Fields of the header (NCCH) that depend on the parts
class NHeaderEditor final
{
public:
    explicit NHeaderEditor(const QByteArray& oldHeader)
        : header(oldHeader)
    {
    }

    template <typename TNumber>
    void SetNumber(qsizetype position, TNumber value)
    {
        qToLittleEndian(value, this->header.data() + position);
    }

    void SetBytes(qsizetype position, const QByteArray& bytes)
    {
        this->header.replace(position, bytes.size(), bytes);
    }

    // In units
    void SetExtent(qsizetype position, quint64 start, quint64 size)
    {
        SetNumber(position, size > 0 ? NPackField::Fit<quint32>(start / N3dsProgram::UNIT) : 0);
        SetNumber(position + 4, GetUnits(size));
    }

    [[nodiscard]] static quint32 GetUnits(quint64 size)
    {
        const quint32 units = NPackField::Fit<quint32>((size + N3dsProgram::UNIT - 1) / N3dsProgram::UNIT);
        return units;
    }

    [[nodiscard]] const QByteArray& GetHeader() const
    {
        return this->header;
    }

private:
    QByteArray header;
};

// A header for a program of the user
[[nodiscard]] QByteArray MakeHeader(const N3dsProgram::NParts& parts, const QByteArray& extendedHeader)
{
    constexpr qsizetype PARTITION_FIELD = 0x108;
    constexpr qsizetype MAKER_FIELD = 0x110;
    constexpr qsizetype VERSION_FIELD = 0x112;
    constexpr qsizetype PROGRAM_FIELD = 0x118;
    constexpr qsizetype PRODUCT_FIELD = 0x150;
    constexpr qsizetype PRODUCT_SIZE = 16;
    constexpr qsizetype PLATFORM_FIELD = 0x18C;
    constexpr qsizetype KIND_FIELD = 0x18D;
    constexpr qsizetype EXTENDED_PROGRAM_FIELD = 0x200;
    constexpr quint8 OLD_3DS = 1;
    constexpr quint8 HAS_FILES = 1;
    constexpr quint8 IS_PROGRAM = 2;
    constexpr quint64 DEFAULT_PROGRAM = 0x000400000FF3FF00; // The same as in programs that other tools make.
    NHeaderEditor header(QByteArray(static_cast<qsizetype>(HEADER_SIZE), '\0'));
    const bool isProgram = !extendedHeader.isEmpty();
    const quint64 programId = isProgram ? qFromLittleEndian<quint64>(extendedHeader.constData() + EXTENDED_PROGRAM_FIELD) : DEFAULT_PROGRAM;
    header.SetBytes(N3dsProgram::MAGIC_FIELD, QByteArrayLiteral("NCCH"));
    header.SetNumber(PARTITION_FIELD, programId);
    header.SetBytes(MAKER_FIELD, QByteArrayLiteral("00"));
    header.SetNumber(VERSION_FIELD, static_cast<quint16>(isProgram ? 2 : 0));
    header.SetNumber(PROGRAM_FIELD, programId);
    header.SetBytes(PRODUCT_FIELD, NPackField::Pad(parts.productCode, PRODUCT_SIZE));
    header.SetNumber(PLATFORM_FIELD, OLD_3DS);
    header.SetNumber(KIND_FIELD, static_cast<quint8>((isProgram ? IS_PROGRAM : 0) | (parts.files.isEmpty() && isProgram ? 0 : HAS_FILES)));
    return header.GetHeader();
}

}

QList<NPackSlot> N3dsProgram::GetSlots(const QString& folder, bool needsProgram)
{
    QList<NPackSlot> places;
    for(const NPartName& name : PART_NAMES)
    {
        QStringList patterns{ QLatin1Char('/') + name.file };
        if(!folder.isEmpty())
        {
            patterns.push_back(folder + QLatin1Char('/') + name.file);
        }
        const bool isRequired = needsProgram && (name.slot == PROGRAM || name.slot == EXTENDED_HEADER);
        places.push_back({ name.slot, NSlotKind::ONE_FILE, patterns, isRequired, {}, {} });
    }
    places.push_back({ NPackSlot::MAIN, NSlotKind::FILES, {}, false, {}, {} });
    places.push_back({ GAME_CODE, NSlotKind::ONE_TEXT, {}, false, {}, QStringLiteral("CTR-P-CTAP") }); // if there is no header
    return places;
}

N3dsProgram::NParts N3dsProgram::GetParts(const NPackJob& job, const QString& folder, const QStringList& otherFolders)
{
    NParts parts;
    for(const NPartName& name : PART_NAMES)
    {
        const NPackItem* const item = job.FindFile(name.slot);
        if(item)
        {
            parts.*name.part = *item;
        }
    }
    parts.productCode = job.values.value(GAME_CODE).toLatin1();
    for(NPackItem item : job.items)
    {
        const bool isOther = std::ranges::any_of(otherFolders, [&item](const QString& other)
                                                 {
                                                     return item.path == other || item.path.startsWith(other + QLatin1Char('/'));
                                                 });
        if(item.slot != NPackSlot::MAIN || isOther)
        {
            continue;
        }
        // Our reader puts the files in folders.
        for(const QString& outer : { folder, QString(FILES_FOLDER) })
        {
            item.path = !outer.isEmpty() && item.path.startsWith(outer + QLatin1Char('/')) ? item.path.sliced(outer.size() + 1) : item.path;
        }
        constexpr std::array<QLatin1StringView, 3> MADE{ QLatin1StringView("header.txt"), QLatin1StringView("titles.txt"), QLatin1StringView("icon.png") };
        const bool isMade = parts.header && std::ranges::find(MADE, item.path) != MADE.end();
        const bool isOuter = item.isDirectory && (item.path == folder || item.path == FILES_FOLDER);
        if(!isMade && !isOuter)
        {
            parts.files.push_back(item);
        }
    }
    return parts;
}

N3dsProgram::NParts N3dsProgram::GetFolderParts(const NPackJob& job, const QString& folder)
{
    NParts parts;
    const QString filesFolder = QStringLiteral("%1/%2/").arg(folder, FILES_FOLDER);
    for(NPackItem item : job.items)
    {
        for(const NPartName& name : PART_NAMES)
        {
            if(item.path == folder + QLatin1Char('/') + name.file)
            {
                parts.*name.part = item;
            }
        }
        if(item.path.startsWith(filesFolder))
        {
            item.path = item.path.sliced(filesFolder.size());
            parts.files.push_back(item);
        }
    }
    return parts;
}

N3dsProgram::NContent N3dsProgram::Make(const NParts& parts, const NPackInput& input)
{
    constexpr quint64 FILES_ALIGNMENT = 0x1000;
    constexpr qsizetype PACKED_FIELD = 0x0D; // of the extended header
    constexpr quint8 IS_CODE_PACKED = 1;
    constexpr quint64 HASHED_SIZE = 0x400; // of the extended header
    NContent content;
    const QByteArray program = ReadPart(parts.program, input);
    content.icon = ReadPart(parts.icon, input);
    content.extendedHeader = ReadPart(parts.extendedHeader, input);
    if(!content.extendedHeader.isEmpty())
    {
        if(content.extendedHeader.size() < static_cast<qsizetype>(HASHED_SIZE))
        {
            ThrowUnsupported(parts.extendedHeader->path);
        }
        content.extendedHeader.resize(static_cast<qsizetype>(EXTENDED_SIZE), '\0');
        // Our reader unpacks programs.
        const quint8 flags = static_cast<quint8>(content.extendedHeader.at(PACKED_FIELD));
        content.extendedHeader[PACKED_FIELD] = static_cast<char>(IsPacked(program) ? flags : flags & ~IS_CODE_PACKED);
    }
    QByteArray oldHeader = ReadPart(parts.header, input).first(std::min<qsizetype>(parts.header ? static_cast<qsizetype>(parts.header->size) : 0, static_cast<qsizetype>(HEADER_SIZE)));
    if(parts.header && oldHeader.size() != static_cast<qsizetype>(HEADER_SIZE))
    {
        ThrowUnsupported(parts.header->path);
    }
    NHeaderEditor header(parts.header ? oldHeader : MakeHeader(parts, content.extendedHeader));

    constexpr qsizetype LOGO_HASH_FIELD = 0x130;
    constexpr qsizetype EXTENDED_HASH_FIELD = 0x160;
    constexpr qsizetype EXTENDED_SIZE_FIELD = 0x180;
    constexpr qsizetype LIBRARIES_FIELD = 0x190;
    constexpr qsizetype LOGO_FIELD = 0x198;
    constexpr qsizetype PROGRAMS_FIELD = 0x1A0;
    constexpr qsizetype FILES_FIELD = 0x1B0;
    constexpr qsizetype HASHED_OFFSET = 8; // from the two fields before, to the size that is hashed
    constexpr qsizetype PROGRAMS_HASH_FIELD = 0x1C0;
    constexpr qsizetype FILES_HASH_FIELD = 0x1E0;
    constexpr qsizetype HASH_SIZE = 32;
    NPackLayout body; // behind the header
    header.SetNumber(EXTENDED_SIZE_FIELD, static_cast<quint32>(content.extendedHeader.isEmpty() ? 0 : HASHED_SIZE));
    header.SetBytes(EXTENDED_HASH_FIELD, content.extendedHeader.isEmpty() ? QByteArray(HASH_SIZE, '\0') : HashBytes(content.extendedHeader.first(static_cast<qsizetype>(HASHED_SIZE))));
    body.AddData(content.extendedHeader);
    const auto addPart = [&](qsizetype field, const QByteArray& data)
    {
        header.SetExtent(field, HEADER_SIZE + body.GetSize(), static_cast<quint64>(data.size()));
        body.AddData(data);
        body.Align(UNIT);
    };
    const QByteArray logo = ReadPart(parts.logo, input);
    header.SetBytes(LOGO_HASH_FIELD, logo.isEmpty() ? QByteArray(HASH_SIZE, '\0') : HashBytes(logo));
    addPart(LOGO_FIELD, logo);
    addPart(LIBRARIES_FIELD, ReadPart(parts.libraries, input));

    std::vector<std::pair<QByteArray, QByteArray>> programs{ { QByteArrayLiteral(".code"), program }, { QByteArrayLiteral("banner"), ReadPart(parts.banner, input) }, { QByteArrayLiteral("icon"), content.icon } };
    std::erase_if(programs, [](const auto& part)
                  {
                      return part.second.isEmpty();
                  });
    const QByteArray programData = programs.empty() ? QByteArray() : MakePrograms(programs);
    addPart(PROGRAMS_FIELD, programData);
    header.SetNumber(PROGRAMS_FIELD + HASHED_OFFSET, quint32{ programData.isEmpty() ? 0U : 1U });
    header.SetBytes(PROGRAMS_HASH_FIELD, programData.isEmpty() ? QByteArray(HASH_SIZE, '\0') : HashBytes(programData.first(static_cast<qsizetype>(HEADER_SIZE))));

    header.SetExtent(FILES_FIELD, 0, 0);
    header.SetNumber(FILES_FIELD + HASHED_OFFSET, quint32{ 0 });
    header.SetBytes(FILES_HASH_FIELD, QByteArray(HASH_SIZE, '\0'));
    if(!parts.files.isEmpty())
    {
        const NRomFsBuilder::NHashed files = NRomFsBuilder::Make(parts.files, input);
        body.AddZeros((0 - (HEADER_SIZE + body.GetSize())) % FILES_ALIGNMENT);
        header.SetExtent(FILES_FIELD, HEADER_SIZE + body.GetSize(), files.layout.GetSize());
        header.SetNumber(FILES_FIELD + HASHED_OFFSET, NHeaderEditor::GetUnits(files.head.size()));
        header.SetBytes(FILES_HASH_FIELD, HashBytes(files.head));
        body.AddLayout(files.layout);
    }

    constexpr qsizetype SIZE_FIELD = 0x104;
    constexpr qsizetype PROGRAM_FIELD = 0x118;
    constexpr qsizetype KEY_FIELD = 0x18B;
    constexpr qsizetype UNIT_FIELD = 0x18E;
    constexpr qsizetype CRYPTO_FIELD = 0x18F;
    constexpr quint8 NO_FILES = 2;
    constexpr quint8 NOT_ENCRYPTED = 4;
    header.SetNumber(SIZE_FIELD, NHeaderEditor::GetUnits(HEADER_SIZE + body.GetSize()));
    header.SetNumber(KEY_FIELD, quint8{ 0 });
    header.SetNumber(UNIT_FIELD, quint8{ 0 });
    header.SetNumber(CRYPTO_FIELD, static_cast<quint8>(NOT_ENCRYPTED | (parts.files.isEmpty() ? NO_FILES : 0)));
    content.header = header.GetHeader();
    content.programId = qFromLittleEndian<quint64>(content.header.constData() + PROGRAM_FIELD);
    content.layout.AddData(content.header);
    content.layout.AddLayout(body);
    return content;
}

}
