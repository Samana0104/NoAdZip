#include "NCriWriter.h"

#include <QFileInfo>

#include "NAdxWriter.h"
#include "NCriTableBuilder.h"
#include "NFilePool.h"
#include "NLaylaPacker.h"
#include "NPackField.h"
#include "NShortSound.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SOUNDS_SUFFIX{ "awb" };
constexpr quint64 ALIGNMENT = 2048;

// Where a file of a pack is
struct NPlace
{
    QByteArray folder;
    QByteArray name;
    quint64 size = 0;
    quint64 fullSize = 0;
    quint64 offset = 0;
};

[[nodiscard]] quint64 Align(quint64 position, quint64 alignment)
{
    return (position + alignment - 1) / alignment * alignment;
}

void WriteZeros(NFileWriter& out, quint64 end)
{
    out.Write(std::vector<quint8>(static_cast<size_t>(end - out.GetPos())));
}

// A table with its own header
[[nodiscard]] std::vector<quint8> MakePart(const QByteArray& mark, const NCriTableBuilder& table)
{
    constexpr quint32 IS_PLAIN = 0xFF;
    const std::vector<quint8> data = table.Build();
    NByteBuilder part;
    part.AddBytes(mark);
    part.AddLe(IS_PLAIN);
    part.AddLe(quint64{ data.size() });
    part.AddBytes(data);
    return part.GetBytes();
}

[[nodiscard]] std::vector<quint8> MakeList(const std::vector<NPlace>& places)
{
    using enum NCriTableBuilder::NField;
    constexpr std::array<NCriTableBuilder::NColumn, 7> COLUMNS{ {
        { "DirName", TEXT },
        { "FileName", TEXT },
        { "FileSize", U32 },
        { "ExtractSize", U32 },
        { "FileOffset", U64 },
        { "ID", U32 },
        { "UserString", ONE_TEXT },
    } };
    NCriTableBuilder table(QByteArrayLiteral("CpkTocInfo"), COLUMNS);
    quint32 id = 0;
    for(const NPlace& place : places)
    {
        table.AddText(place.folder);
        table.AddText(place.name);
        table.AddNumber(place.size);
        table.AddNumber(place.fullSize);
        table.AddNumber(place.offset);
        table.AddNumber(id++);
    }
    const std::vector<quint8> part = MakePart(QByteArrayLiteral("TOC "), table);
    return part;
}

// Games expect all of these columns, also the empty ones.
[[nodiscard]] std::vector<quint8> MakeHead(const std::vector<NPlace>& places, quint64 listSize, quint64 contentOffset, quint64 contentSize)
{
    using enum NCriTableBuilder::NField;
    constexpr quint64 VERSION = 7;
    constexpr quint64 REVISION = 14;
    constexpr quint64 HAS_NAMES = 1; // how the game finds its files
    constexpr std::array<NCriTableBuilder::NColumn, 44> COLUMNS{ {
        { "UpdateDateTime", U64 },
        { "FileSize", NO_U64 },
        { "ContentOffset", U64 },
        { "ContentSize", U64 },
        { "TocOffset", U64 },
        { "TocSize", U64 },
        { "TocCrc", NO_U32 },
        { "HtocOffset", NO_U64 },
        { "HtocSize", NO_U64 },
        { "EtocOffset", U64 },
        { "EtocSize", U64 },
        { "ItocOffset", NO_U64 },
        { "ItocSize", NO_U64 },
        { "ItocCrc", NO_U32 },
        { "GtocOffset", NO_U64 },
        { "GtocSize", NO_U64 },
        { "GtocCrc", NO_U32 },
        { "HgtocOffset", NO_U64 },
        { "HgtocSize", NO_U64 },
        { "EnabledPackedSize", U64 },
        { "EnabledDataSize", U64 },
        { "TotalDataSize", NO_U64 },
        { "Tocs", NO_U32 },
        { "Files", U32 },
        { "Groups", U32 },
        { "Attrs", U32 },
        { "TotalFiles", NO_U32 },
        { "Directories", NO_U32 },
        { "Updates", NO_U32 },
        { "Version", U16 },
        { "Revision", U16 },
        { "Align", U16 },
        { "Sorted", U16 },
        { "EnableFileName", U16 },
        { "EID", NO_U16 },
        { "CpkMode", U32 },
        { "Tvers", TEXT },
        { "Comment", NO_TEXT },
        { "Codec", U32 },
        { "DpkItoc", U32 },
        { "EnableTocCrc", U16 },
        { "EnableFileCrc", U16 },
        { "CrcMode", U32 },
        { "CrcTable", BYTES },
    } };
    quint64 size = 0;
    quint64 fullSize = 0;
    for(const NPlace& place : places)
    {
        size += place.size;
        fullSize += place.fullSize;
    }
    NCriTableBuilder table(QByteArrayLiteral("CpkHeader"), COLUMNS);
    const auto addNumbers = [&table](std::initializer_list<quint64> numbers)
    {
        for(const quint64 number : numbers)
        {
            table.AddNumber(number);
        }
    };
    addNumbers({ 1, contentOffset, contentSize, ALIGNMENT, listSize, 0, 0, size, fullSize });
    addNumbers({ places.size(), 0, 0, VERSION, REVISION, ALIGNMENT, 1, 1, HAS_NAMES });
    table.AddText(QByteArrayLiteral("NoAdZip"));
    addNumbers({ 0, 0, 0, 0, 0 });
    table.AddNoBytes();
    const std::vector<quint8> part = MakePart(QByteArrayLiteral("CPK "), table);
    return part;
}

void WritePack(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr QByteArrayView OWNER{ "(c)CRI" }; // at the end of the header
    QList<NPackItem> files = job.GetFiles();
    std::ranges::sort(files, {}, [](const NPackItem& file)
                      {
                          return std::pair(file.path.toLower(), file.path);
                      });
    std::vector<NPlace> places;
    for(const NPackItem& file : files)
    {
        const QByteArray path = NPackField::GetPath(file, '/');
        const qsizetype slash = path.lastIndexOf('/');
        NPlace& place = places.emplace_back();
        place.folder = path.left(std::max<qsizetype>(slash, 0));
        place.name = path.sliced(slash + 1);
        place.fullSize = file.size;
    }
    // The list has the same size when its numbers are known.
    const quint64 listSize = MakeList(places).size();
    const quint64 contentOffset = Align(ALIGNMENT + listSize, ALIGNMENT);
    WriteZeros(out, contentOffset);
    size_t index = 0;
    NFilePool::Run(files, input, [level = job.level](std::span<const quint8> data)
                   {
                       std::vector<quint8> packed = NLaylaPacker::Pack(data, level);
                       return packed;
                   },
                   [&input, &out, &places, &index](const NPackItem& file, std::span<const quint8> packed)
                   {
                       NPlace& place = places[index++];
                       WriteZeros(out, Align(out.GetPos(), ALIGNMENT));
                       place.offset = out.GetPos() - ALIGNMENT; // counts from the list
                       if(packed.empty())
                       {
                           input.Copy(file, out);
                       }
                       else
                       {
                           out.Write(packed);
                       }
                       place.size = out.GetPos() - ALIGNMENT - place.offset;
                   });
    WriteZeros(out, Align(out.GetPos(), ALIGNMENT));
    out.WriteAt(0, MakeHead(places, listSize, contentOffset, out.GetPos() - contentOffset));
    out.WriteAt(ALIGNMENT - static_cast<quint64>(OWNER.size()), std::span(reinterpret_cast<const quint8*>(OWNER.data()), static_cast<size_t>(OWNER.size())));
    out.WriteAt(ALIGNMENT, MakeList(places));
}

void WriteSounds(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint8 VERSION = 1;
    constexpr quint16 SOUND_ALIGNMENT = 32;
    constexpr quint64 HEAD_SIZE = 16;
    QList<NPackItem> files = job.GetFiles();
    std::ranges::sort(files, {}, &NPackItem::path);
    // The game knows the sounds by their numbers. Our names are these numbers.
    std::set<quint16> ids;
    std::vector<quint16> places;
    bool areNumbers = true;
    for(const NPackItem& file : files)
    {
        bool isNumber = false;
        const quint16 id = QFileInfo(file.path).completeBaseName().toUShort(&isNumber);
        areNumbers = areNumbers && isNumber && ids.insert(id).second;
        places.push_back(id);
    }
    std::vector<std::optional<NShortSound>> sounds;
    std::vector<quint64> sizes;
    for(const NPackItem& file : files)
    {
        const QString suffix = QFileInfo(file.path).suffix().toLower();
        const bool isReady = suffix == QLatin1StringView("hca") || suffix == QLatin1StringView("adx");
        std::optional<NShortSound>& sound = sounds.emplace_back();
        if(!isReady)
        {
            sound.emplace(file);
        }
        sizes.push_back(isReady ? file.size : NAdxWriter::GetSize(*sound));
    }

    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("AFS2"));
    head.AddU8(VERSION);
    head.AddU8(sizeof(quint32)); // the size of the places
    head.AddU8(sizeof(quint16)); // and of the numbers
    head.AddU8(0);
    head.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(files.size())));
    head.AddLe(quint16{ 0 });
    head.AddLe(SOUND_ALIGNMENT);
    head.AddLe(quint16{ 0 }); // no key
    for(size_t index = 0; index < places.size(); index++)
    {
        head.AddLe(areNumbers ? places[index] : static_cast<quint16>(index));
    }
    quint64 end = HEAD_SIZE + places.size() * (sizeof(quint16) + sizeof(quint32)) + sizeof(quint32);
    head.AddLe(NPackField::Fit<quint32>(end));
    for(const quint64 size : sizes)
    {
        end = Align(end, SOUND_ALIGNMENT) + size;
        head.AddLe(NPackField::Fit<quint32>(end));
    }
    out.Write(head.GetBytes());
    for(size_t index = 0; index < sounds.size(); index++)
    {
        WriteZeros(out, Align(out.GetPos(), SOUND_ALIGNMENT));
        if(sounds[index])
        {
            NAdxWriter::WriteSound(*sounds[index], input.GetMonitor(), out);
        }
        else
        {
            input.Copy(files[static_cast<qsizetype>(index)], out);
        }
    }
}

}

QStringList NCriWriter::GetSuffixes() const
{
    return { QStringLiteral("cpk"), SOUNDS_SUFFIX };
}

QList<NPackSlot> NCriWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NCriWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NCriWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.suffix == SOUNDS_SUFFIX)
    {
        WriteSounds(job, input, out);
    }
    else
    {
        WritePack(job, input, out);
    }
}

}
