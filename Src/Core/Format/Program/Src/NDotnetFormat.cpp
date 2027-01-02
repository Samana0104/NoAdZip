#include "NDotnetFormat.h"

#include "NFileSource.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NPeParser.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

// The starter of the program has this mark, with the place of the list in front of it. It is the SHA-256 of ".net core bundle".
const QByteArray& GetMark()
{
    static const QByteArray MARK = QByteArray::fromHex("8b1202b96a612038727b930214d7a03213f5b9e6efae3318ee3b2dce24b36aae");
    return MARK;
}

// Where the mark can be. Programs with the whole of .NET in them are large, so only their data is searched.
std::vector<NExtent> GetPlaces(const NFileReader& file)
{
    constexpr quint64 MAX_SEARCH = 32 * 1024 * 1024;
    std::vector<NExtent> places;
    const NPeParser program(file);
    for(const NPeSection& section : program.GetSections())
    {
        if(section.name == QLatin1StringView(".data"))
        {
            places.push_back({ section.data.offset, std::min(section.data.size, MAX_SEARCH) });
        }
    }
    if(!program.IsProgram())
    {
        places.push_back({ 0, MAX_SEARCH });
    }
    return places;
}

std::optional<quint64> FindList(const NFileReader& file)
{
    constexpr quint64 MIN_LIST = 12;
    constexpr qsizetype PLACE_SIZE = sizeof(quint64);
    std::optional<quint64> list;
    if(!NProgramFile::IsProgram(file))
    {
        return list;
    }
    for(const NExtent& place : GetPlaces(file))
    {
        const QByteArray data = file.Peek(place.offset, static_cast<size_t>(place.size));
        const qsizetype mark = data.indexOf(GetMark());
        if(mark >= PLACE_SIZE)
        {
            const quint64 position = NByteParser(data.sliced(mark - PLACE_SIZE, PLACE_SIZE)).ReadLe64();
            const bool isPlace = position > place.offset && file.GetSize() >= MIN_LIST && position < file.GetSize() - MIN_LIST; // 0 for a program without files
            list = isPlace ? std::optional(position) : list;
        }
    }
    return list;
}

// The length is a number with seven bits in each byte.
QString ReadText(NByteParser& parser)
{
    constexpr quint8 MORE = 0x80;
    constexpr unsigned GROUP_BITS = 7;
    const quint8 first = parser.ReadU8();
    quint64 size = first & ~MORE;
    if((first & MORE) != 0)
    {
        size |= quint64{ parser.ReadU8() } << GROUP_BITS; // names are never longer than two bytes can say
    }
    const QString text = QString::fromUtf8(parser.ReadBytes(size));
    return text;
}

}

QStringList NDotnetFormat::GetSuffixes() const
{
    return { QStringLiteral("exe") };
}

bool NDotnetFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindList(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NDotnetFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint32 FIRST_NEW_VERSION = 2; // .NET 5
    constexpr quint32 PACKED_VERSION = 6;
    constexpr quint64 NEW_HEAD = 5 * sizeof(quint64);
    constexpr quint64 MAX_LIST = 64 * 1024 * 1024;
    constexpr quint64 MIN_ITEM = 18;
    const std::optional<quint64> start = FindList(*file);
    if(!start)
    {
        ThrowDamaged();
    }
    NByteParser list(file->ReadBlock(*start, std::min(MAX_LIST, file->GetSize() - *start)));
    const quint32 version = list.ReadLe32();
    list.Skip(sizeof(quint32));
    const quint32 count = list.ReadLe32();
    NGamePack::CheckCount(count, MIN_ITEM, list.GetLeft());
    [[maybe_unused]] const QString id = ReadText(list);
    list.Skip(version >= FIRST_NEW_VERSION ? NEW_HEAD : 0);
    auto reader = std::make_unique<NPackedReader>();
    for(quint32 index = 0; index < count; index++)
    {
        const quint64 offset = list.ReadLe64();
        const quint64 size = list.ReadLe64();
        const quint64 packedSize = version >= PACKED_VERSION ? list.ReadLe64() : 0;
        list.Skip(sizeof(quint8)); // kind
        const QString path = NGamePack::CleanPath(ReadText(list));
        const quint64 stored = packedSize > 0 ? packedSize : size;
        if(offset > file->GetSize() || stored > file->GetSize() - offset || size > static_cast<quint64>(std::numeric_limits<qint64>::max()))
        {
            ThrowDamaged();
        }
        if(packedSize == 0)
        {
            NGamePack::AddStored(*reader, file, path, { offset, size });
        }
        else
        {
            NArchiveEntry entry;
            entry.path = path;
            entry.size = static_cast<qint64>(size);
            reader->AddFile(std::move(entry), size, std::nullopt, [file, offset, packedSize]
                            {
                                NSourcePtr source = std::make_unique<NInflateDecoder>(MakeInput(std::make_unique<NFileSource>(file, offset, packedSize)));
                                return source;
                            });
        }
    }
    return reader;
}

}
