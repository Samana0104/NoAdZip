#include "NNintendoDsWriter.h"

#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NNintendoBlock.h"
#include "NNitroNames.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView PROGRAM_9{ "program9" };
constexpr QLatin1StringView PROGRAM_7{ "program7" };
constexpr QLatin1StringView HEADER{ "cartridgeHeader" };
constexpr QLatin1StringView BANNER{ "banner" };
constexpr QLatin1StringView OVERLAYS{ "overlays" };
constexpr QLatin1StringView TITLE{ "title" };
constexpr QLatin1StringView GAME_CODE{ "gameCode" };
constexpr quint64 MAX_PROGRAM_SIZE = 64 * 1024 * 1024;
constexpr quint64 ALIGNMENT = 0x200;

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

[[nodiscard]] bool IsPacked(const QByteArray& program)
{
    const qsizetype footerSize = std::min<qsizetype>(program.size(), NNintendoBlock::FOOTER_SIZE);
    const bool isPacked = NNintendoBlock::GetBackwardSize(ToSpan(program).last(static_cast<size_t>(footerSize)), static_cast<size_t>(program.size())).has_value();
    return isPacked;
}

// Our reader unpacks programs. Then the program must not try to unpack itself, so this clears where its packed data ended.
[[nodiscard]] QByteArray ClearPackedEnd(QByteArray program)
{
    const QByteArray mark = QByteArrayLiteral("\x21\x06\xC0\xDE\xDE\xC0\x06\x21");
    constexpr qsizetype DISTANCE = 8;
    constexpr qsizetype FIELD_SIZE = 4;
    const qsizetype position = program.indexOf(mark) - DISTANCE;
    if(position >= 0 && !IsPacked(program))
    {
        program.replace(position, FIELD_SIZE, QByteArray(FIELD_SIZE, '\0'));
    }
    return program;
}

class NCartridgeBuilder final
{
public:
    NCartridgeBuilder(const NPackJob& job, const NPackInput& input)
        : job(job)
        , input(input)
    {
    }

    void Write(NFileWriter& out)
    {
        ReadHeader();
        this->content.AddZeros(HEADER_SIZE);
        AddProgram(PROGRAM_9, PROGRAM_9_FIELD, OVERLAYS_9_FIELD, QStringLiteral("overlay9"));
        AddProgram(PROGRAM_7, PROGRAM_7_FIELD, OVERLAYS_7_FIELD, QStringLiteral("overlay7"));

        const QList<NPackItem> gameFiles = GetGameFiles();
        const NPackTree tree(gameFiles);
        const NNitroNames names(tree.GetRoot(), NPackField::Fit<quint16>(this->overlayPlaces.size()));
        SetExtent(NAMES_FIELD, this->content.GetSize(), names.GetTable().size());
        this->content.AddData(names.GetTable());
        this->content.Align(ALIGNMENT);

        // The places of the files come before the files.
        constexpr quint64 PLACE_SIZE = 8;
        const quint64 placesStart = this->content.GetSize();
        const quint64 placesSize = (this->overlayPlaces.size() + names.GetFiles().size()) * PLACE_SIZE;
        const auto align = [](quint64 position)
        {
            return (position + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        };
        const NPackItem* const banner = this->job.FindFile(BANNER);
        const quint64 bannerStart = align(placesStart + placesSize);
        quint64 position = align(bannerStart + (banner ? banner->size : 0));
        NByteBuilder places;
        const auto addPlace = [&places](quint64 start, quint64 size)
        {
            places.AddLe(NPackField::Fit<quint32>(start));
            places.AddLe(NPackField::Fit<quint32>(start + size));
        };
        for(const auto& [start, size] : this->overlayPlaces)
        {
            addPlace(start, size);
        }
        for(const NPackItem* file : names.GetFiles())
        {
            addPlace(position, file->size);
            position = align(position + file->size);
        }
        SetExtent(PLACES_FIELD, placesStart, placesSize);
        this->content.AddData(places.GetBytes());
        this->content.Align(ALIGNMENT);
        SetNumber(BANNER_FIELD, banner ? NPackField::Fit<quint32>(bannerStart) : 0);
        if(banner)
        {
            this->content.AddFile(*banner);
            this->content.Align(ALIGNMENT);
        }
        for(const NPackItem* file : names.GetFiles())
        {
            this->content.AddFile(*file);
            this->content.Align(ALIGNMENT);
        }
        FinishHeader();
        this->content.Write(this->input, out);
        out.WriteAt(0, ToSpan(this->header));
    }

private:
    static constexpr quint64 HEADER_SIZE = 0x4000;
    static constexpr qsizetype PROGRAM_9_FIELD = 0x20;
    static constexpr qsizetype PROGRAM_7_FIELD = 0x30;
    static constexpr qsizetype NAMES_FIELD = 0x40;
    static constexpr qsizetype PLACES_FIELD = 0x48;
    static constexpr qsizetype OVERLAYS_9_FIELD = 0x50;
    static constexpr qsizetype OVERLAYS_7_FIELD = 0x58;
    static constexpr qsizetype BANNER_FIELD = 0x68;

    void SetNumber(qsizetype position, quint32 value)
    {
        qToLittleEndian(value, this->header.data() + position);
    }

    void SetExtent(qsizetype position, quint64 start, quint64 size)
    {
        SetNumber(position, size > 0 ? NPackField::Fit<quint32>(start) : 0);
        SetNumber(position + static_cast<qsizetype>(sizeof(quint32)), NPackField::Fit<quint32>(size));
    }

    // Without the header of a game, this makes one for a program of the user.
    void ReadHeader()
    {
        constexpr qsizetype TITLE_SIZE = 12;
        constexpr qsizetype GAME_CODE_SIZE = 4;
        constexpr quint32 PROGRAM_9_ADDRESS = 0x02000000;
        constexpr quint32 PROGRAM_7_ADDRESS = 0x037F8000;
        constexpr qsizetype CHECKSUM_FIELD = 0x15C;
        constexpr quint16 LOGO_CHECKSUM = 0xCF56; // Every cartridge has the same logo.
        const NPackItem* const file = this->job.FindFile(HEADER);
        if(file)
        {
            this->header = this->input.Read(*file, HEADER_SIZE);
            this->header.resize(static_cast<qsizetype>(HEADER_SIZE), '\0');
            return;
        }
        const QByteArray title = NPackField::Pad(this->job.values.value(TITLE).toLatin1(), TITLE_SIZE);
        const QByteArray gameCode = this->job.values.value(GAME_CODE).toLatin1().leftJustified(GAME_CODE_SIZE, '#', true);
        this->header = NPackField::Pad(title + gameCode, static_cast<qsizetype>(HEADER_SIZE));
        for(const auto& [field, address] : { std::pair(PROGRAM_9_FIELD, PROGRAM_9_ADDRESS), std::pair(PROGRAM_7_FIELD, PROGRAM_7_ADDRESS) })
        {
            SetNumber(field + 4, address); // where it starts
            SetNumber(field + 8, address);
        }
        qToLittleEndian(LOGO_CHECKSUM, this->header.data() + CHECKSUM_FIELD);
    }

    void AddProgram(const QString& slot, qsizetype field, qsizetype overlayField, const QString& overlayName)
    {
        constexpr qsizetype SIZE_FIELD = 12; // The addresses are between the place and the size.
        const QByteArray program = ClearPackedEnd(this->input.Read(this->job.GetFile(slot), MAX_PROGRAM_SIZE));
        SetNumber(field, NPackField::Fit<quint32>(this->content.GetSize()));
        SetNumber(field + SIZE_FIELD, static_cast<quint32>(program.size()));
        this->content.AddData(program);
        this->content.Align(ALIGNMENT);
        AddOverlays(overlayField, overlayName);
    }

    // Parts of the program that are only loaded when they are needed. The table comes from the original game.
    void AddOverlays(qsizetype field, const QString& name)
    {
        constexpr size_t ITEM_SIZE = 32;
        constexpr size_t NUMBER_FIELD = 24;
        constexpr size_t FLAG_FIELD = 31;
        constexpr quint8 IS_PACKED = 1;
        const QList<NPackItem> files = this->job.GetFiles(OVERLAYS);
        const auto find = [&files](const QString& path)
        {
            const auto found = std::ranges::find(files, path, &NPackItem::path);
            if(found == files.end())
            {
                throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, path);
            }
            return *found;
        };
        const bool hasOverlays = std::ranges::any_of(files, [&name](const NPackItem& file)
                                                     {
                                                         return file.path.startsWith(name);
                                                     });
        if(!hasOverlays)
        {
            SetExtent(field, 0, 0);
            return;
        }
        QByteArray table = this->input.Read(find(name + QStringLiteral(".bin")), MAX_PROGRAM_SIZE);
        const quint64 tableStart = this->content.GetSize();
        const quint64 tableSize = static_cast<quint64>(table.size());
        SetExtent(field, tableStart, tableSize);
        NPackLayout overlays;
        const quint64 overlayStart = (tableStart + tableSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        for(size_t start = 0; start + ITEM_SIZE <= tableSize; start += ITEM_SIZE)
        {
            char* const item = table.data() + start;
            const quint32 number = qFromLittleEndian<quint32>(item);
            const NPackItem overlay = find(QStringLiteral("%1/overlay_%2.bin").arg(name).arg(number, 4, 10, QLatin1Char('0')));
            const QByteArray data = this->input.Read(overlay, MAX_PROGRAM_SIZE);
            qToLittleEndian(static_cast<quint32>(this->overlayPlaces.size()), item + NUMBER_FIELD);
            if(!IsPacked(data))
            {
                item[FLAG_FIELD] = static_cast<char>(static_cast<quint8>(item[FLAG_FIELD]) & ~IS_PACKED);
            }
            this->overlayPlaces.emplace_back(overlayStart + overlays.GetSize(), overlay.size);
            overlays.AddData(data);
            overlays.Align(ALIGNMENT);
        }
        this->content.AddData(table);
        this->content.Align(ALIGNMENT);
        this->content.AddLayout(overlays);
    }

    // The files of the game, without the folder that our reader puts them in
    [[nodiscard]] QList<NPackItem> GetGameFiles() const
    {
        constexpr QLatin1StringView FOLDER{ "data" };
        const bool isFromReader = this->job.FindFile(HEADER) != nullptr;
        QList<NPackItem> files;
        for(NPackItem item : this->job.items)
        {
            // Our reader makes these two to show what is in the header and in the banner.
            const bool isMade = isFromReader && (item.path == QLatin1StringView("header.txt") || item.path == QLatin1StringView("icon.png"));
            if(item.slot != NPackSlot::MAIN || isMade || (item.isDirectory && item.path == FOLDER) || (item.isDirectory && item.path.startsWith(QLatin1StringView("overlay"))))
            {
                continue;
            }
            item.path = item.path.startsWith(FOLDER + QLatin1Char('/')) ? item.path.sliced(FOLDER.size() + 1) : item.path;
            files.push_back(item);
        }
        return files;
    }

    void FinishHeader()
    {
        constexpr qsizetype UNIT_FIELD = 0x12;
        constexpr qsizetype CAPACITY_FIELD = 0x14;
        constexpr qsizetype SIZE_FIELD = 0x80;
        constexpr qsizetype HEADER_SIZE_FIELD = 0x84;
        constexpr qsizetype CHECKSUM_FIELD = 0x15E;
        constexpr quint64 SMALLEST_CHIP = 128 * 1024;
        constexpr quint16 CHECKSUM_START = 0xFFFF;
        const quint64 size = this->content.GetSize();
        char capacity = 0;
        while((SMALLEST_CHIP << capacity) < size)
        {
            capacity++;
        }
        this->header[UNIT_FIELD] = 0; // Parts that only the DSi has are left out.
        this->header[CAPACITY_FIELD] = capacity;
        SetNumber(SIZE_FIELD, NPackField::Fit<quint32>(size));
        SetNumber(HEADER_SIZE_FIELD, HEADER_SIZE);
        const quint16 checksum = NCrc16Checksum::Calculate(CHECKSUM_START, ToSpan(this->header).data(), static_cast<size_t>(CHECKSUM_FIELD));
        qToLittleEndian(checksum, this->header.data() + CHECKSUM_FIELD);
    }

    const NPackJob& job;
    const NPackInput& input;
    QByteArray header;
    NPackLayout content;                                    // with zeros instead of the header
    std::vector<std::pair<quint64, quint64>> overlayPlaces; // where they start, and their sizes
};

}

QStringList NNintendoDsWriter::GetSuffixes() const
{
    return { QStringLiteral("nds"), QStringLiteral("srl"), QStringLiteral("dsi") };
}

QList<NPackSlot> NNintendoDsWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { PROGRAM_9, NSlotKind::ONE_FILE, { QStringLiteral("/arm9.bin") }, true, {}, {} },
        { PROGRAM_7, NSlotKind::ONE_FILE, { QStringLiteral("/arm7.bin") }, true, {}, {} },
        { HEADER, NSlotKind::ONE_FILE, { QStringLiteral("/header.bin") }, false, {}, {} },
        { BANNER, NSlotKind::ONE_FILE, { QStringLiteral("/banner.bin") }, false, {}, {} },
        { OVERLAYS, NSlotKind::FILES, { QStringLiteral("/overlay9.bin"), QStringLiteral("/overlay7.bin"), QStringLiteral("overlay9/*"), QStringLiteral("overlay7/*") }, false, {}, {} },
        { NPackSlot::MAIN, NSlotKind::FILES, {}, false, {}, {} },
        { TITLE, NSlotKind::ONE_TEXT, {}, false, {}, {} }, // if there is no header
        { GAME_CODE, NSlotKind::ONE_TEXT, {}, false, {}, {} },
    };
}

bool NNintendoDsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NNintendoDsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NCartridgeBuilder(job, input).Write(out);
}

}
