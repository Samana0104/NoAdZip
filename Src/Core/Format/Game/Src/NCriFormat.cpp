#include "NCriFormat.h"

#include <QtEndian>

#include "NCriTable.h"
#include "NGamePack.h"
#include "NHcaHead.h"
#include "NLaylaBlock.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEAD_SIZE = 16;
constexpr QLatin1StringView PACK_MARK{ "CPK " };
constexpr QLatin1StringView SOUNDS_MARK{ "AFS2" };

[[nodiscard]] bool HasMark(const NFileReader& file, quint64 offset, QLatin1StringView mark)
{
    return file.Peek(offset, static_cast<size_t>(mark.size())) == mark;
}

// Reads a table with its own header.
[[nodiscard]] NCriTable ReadTable(const NFileReader& file, quint64 offset, QLatin1StringView mark)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    if(!HasMark(file, offset, mark))
    {
        ThrowDamaged();
    }
    const quint64 size = qFromLittleEndian<quint64>(file.ReadBlock(offset + 2 * sizeof(quint32), sizeof(quint64)).constData());
    if(size > MAX_SIZE)
    {
        ThrowDamaged();
    }
    NCriTable table(file.ReadBlock(offset + PART_HEAD_SIZE, size));
    return table;
}

// A file of a pack, which can be packed
void AddFile(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data, quint64 size)
{
    constexpr quint64 MAX_PACKED = 1024ULL * 1024 * 1024;
    const bool isPacked = size != data.size && file->Peek(data.offset, NLaylaBlock::MARK.size()) == QByteArrayView(NLaylaBlock::MARK);
    if(!isPacked)
    {
        NGamePack::AddStored(reader, file, path, data);
        return;
    }
    if(data.size > MAX_PACKED)
    {
        ThrowDamaged();
    }
    NGamePack::AddMade(reader, path, static_cast<qint64>(size), [file, data]
                       {
                           const QByteArray packed = file->ReadBlock(data.offset, data.size);
                           const std::vector<quint8> made = NLaylaBlock::Unpack({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) });
                           return QByteArray(reinterpret_cast<const char*>(made.data()), static_cast<qsizetype>(made.size()));
                       });
}

[[nodiscard]] NArchiveReaderPtr OpenPack(const NFileReaderPtr& file)
{
    const NCriTable head = ReadTable(*file, 0, PACK_MARK);
    const quint64 content = head.FindNumber(0, "ContentOffset").value_or(0);
    const quint64 names = head.FindNumber(0, "TocOffset").value_or(0);
    const quint64 numbers = head.FindNumber(0, "ItocOffset").value_or(0);
    auto reader = std::make_unique<NPackedReader>();
    if(names != 0)
    {
        // The places count from the list of names, or from the files if they come first.
        const quint64 base = content == 0 ? names : std::min(content, names);
        const NCriTable list = ReadTable(*file, names, QLatin1StringView("TOC "));
        for(quint32 row = 0; row < list.GetRowCount(); row++)
        {
            const QString folder = NNameDecoder::Decode(list.GetText(row, "DirName"));
            QString name = NNameDecoder::Decode(list.GetText(row, "FileName"));
            name = name.isEmpty() ? QString::number(list.FindNumber(row, "ID").value_or(row)) : name;
            const quint64 size = list.FindNumber(row, "FileSize").value_or(0);
            const quint64 offset = base + list.FindNumber(row, "FileOffset").value_or(0);
            AddFile(*reader, file, NGamePack::CleanPath(folder.isEmpty() ? name : folder + QLatin1Char('/') + name), { offset, size }, list.FindNumber(row, "ExtractSize").value_or(size));
        }
        return reader;
    }
    if(numbers == 0)
    {
        ThrowDamaged();
    }

    // Without names, the files only have numbers, and follow each other in that order.
    struct NItem
    {
        quint64 size = 0;
        quint64 fullSize = 0;
    };
    const NCriTable list = ReadTable(*file, numbers, QLatin1StringView("ITOC"));
    const quint64 alignment = std::max<quint64>(head.FindNumber(0, "Align").value_or(1), 1);
    const quint64 tableStart = numbers + PART_HEAD_SIZE;
    std::map<quint64, NItem> items;
    const auto addItems = [&items](const NCriTable& table)
    {
        for(quint32 row = 0; row < table.GetRowCount(); row++)
        {
            const quint64 size = table.FindNumber(row, "FileSize").value_or(0);
            items[table.FindNumber(row, "ID").value_or(row)] = { size, table.FindNumber(row, "ExtractSize").value_or(size) };
        }
    };
    bool hasParts = false;
    for(const char* const part : { "DataL", "DataH" }) // small and large files
    {
        const NExtent inner = list.GetBytes(0, part);
        if(inner.size > 0)
        {
            hasParts = true;
            addItems(NCriTable(file->ReadBlock(tableStart + inner.offset, inner.size)));
        }
    }
    if(!hasParts)
    {
        addItems(list);
    }
    quint64 offset = content;
    for(const auto& [id, item] : items)
    {
        offset = (offset + alignment - 1) / alignment * alignment;
        if(item.size > file->GetSize() || offset > file->GetSize())
        {
            ThrowDamaged();
        }
        const QString suffix = item.size == item.fullSize ? NProgramFile::GuessSuffix(*file, { offset, item.size }) : QStringLiteral("bin");
        AddFile(*reader, file, QStringLiteral("%1.%2").arg(id, 5, 10, QLatin1Char('0')).arg(suffix), { offset, item.size }, item.fullSize);
        offset += item.size;
    }
    return reader;
}

// A pack of sounds. Only numbers stand for them.
void AddSounds(NPackedReader& reader, const NFileReaderPtr& file, quint64 start, const QString& folder)
{
    constexpr quint64 HEAD_SIZE = 16;
    NByteParser head(file->ReadBlock(start, HEAD_SIZE));
    head.Skip(SOUNDS_MARK.size() + 1); // also the version
    const quint8 placeSize = head.ReadU8();
    const quint8 idSize = head.ReadU8();
    head.Skip(1);
    const quint32 count = head.ReadLe32();
    const quint64 alignment = std::max<quint64>(head.ReadLe16(), 1);
    const auto readNumber = [](NByteParser& parser, quint8 size)
    {
        switch(size)
        {
        case sizeof(quint16):
            return quint64{ parser.ReadLe16() };
        case sizeof(quint32):
            return quint64{ parser.ReadLe32() };
        case sizeof(quint64):
            return parser.ReadLe64();
        default:
            ThrowDamaged();
        }
    };
    const quint64 itemSize = quint64{ placeSize } + idSize;
    NGamePack::CheckCount(count, itemSize, file->GetSize() - std::min(start, file->GetSize()));
    NByteParser list(file->ReadBlock(start + HEAD_SIZE, count * itemSize + placeSize));
    std::vector<quint64> ids(count);
    for(quint64& id : ids)
    {
        id = readNumber(list, idSize);
    }
    quint64 place = readNumber(list, placeSize);
    for(const quint64 id : ids)
    {
        const quint64 next = readNumber(list, placeSize);
        const quint64 begin = (place + alignment - 1) / alignment * alignment;
        if(begin > next)
        {
            ThrowDamaged();
        }
        const NExtent data{ start + begin, next - begin };
        const QByteArray mark = file->Peek(data.offset, static_cast<size_t>(std::min<quint64>(data.size, HEAD_SIZE)));
        const QString suffix = NHcaHead::GetSize(mark) > 0 ? QStringLiteral("hca") : mark.startsWith(QByteArrayView("\x80\0", 2)) ? QStringLiteral("adx")
                                                                                                                                  : NProgramFile::GuessSuffix(mark);
        NGamePack::AddStored(reader, file, QStringLiteral("%1%2.%3").arg(folder).arg(id, 5, 10, QLatin1Char('0')).arg(suffix), data);
        place = next;
    }
}

// The list of the sounds that a game plays. Short sounds are in it, and the others in a pack next to it.
[[nodiscard]] NArchiveReaderPtr OpenSoundList(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const NCriTable table(file->ReadBlock(0, file->GetSize()));
    const NExtent sounds = table.GetBytes(0, "AwbFile");
    auto reader = std::make_unique<NPackedReader>();
    if(sounds.size > 0 && HasMark(*file, sounds.offset, SOUNDS_MARK))
    {
        AddSounds(*reader, file, sounds.offset, {});
    }
    // The names of the sounds, and what the game does with them
    for(const QByteArray& name : table.GetNames())
    {
        const NExtent part = table.GetBytes(0, name);
        if(part.size > 0 && name != "AwbFile")
        {
            NGamePack::AddStored(*reader, file, QStringLiteral("Parts/") + NProgramFile::CleanName(QString::fromUtf8(name)) + (HasMark(*file, part.offset, NCriTable::MARK) ? QStringLiteral(".utf") : QStringLiteral(".bin")), part);
        }
    }
    return reader;
}

}

QStringList NCriFormat::GetSuffixes() const
{
    return { QStringLiteral("cpk"), QStringLiteral("awb"), QStringLiteral("acb") };
}

bool NCriFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = (HasMark(file, 0, PACK_MARK) && file.GetSize() > PART_HEAD_SIZE) || HasMark(file, 0, SOUNDS_MARK) || HasMark(file, 0, NCriTable::MARK);
    return isMatch;
}

NArchiveReaderPtr NCriFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader;
    if(HasMark(*file, 0, SOUNDS_MARK))
    {
        auto sounds = std::make_unique<NPackedReader>();
        AddSounds(*sounds, file, 0, {});
        reader = std::move(sounds);
    }
    else
    {
        reader = HasMark(*file, 0, PACK_MARK) ? OpenPack(file) : OpenSoundList(file);
    }
    return reader;
}

}
