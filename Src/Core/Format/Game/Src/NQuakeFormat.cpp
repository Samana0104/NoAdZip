#include "NQuakeFormat.h"

#include "NGamePack.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 12;

[[nodiscard]] bool IsLevelLump(const QByteArray& name)
{
    static constexpr std::array NAMES{ "THINGS", "LINEDEFS", "SIDEDEFS", "VERTEXES", "SEGS", "SSECTORS", "NODES", "SECTORS", "REJECT", "BLOCKMAP", "BEHAVIOR",
                                       "SCRIPTS", "LEAFS", "LIGHTS", "MACROS", "GL_VERT", "GL_SEGS", "GL_SSECT", "GL_NODES", "GL_PVS", "TEXTMAP", "ZNODES", "DIALOGUE", "ENDMAP" };
    const bool isLevelLump = std::ranges::find(NAMES, name, [](const char* known)
                                               {
                                                   return QByteArray(known);
                                               }) != NAMES.end();
    return isLevelLump;
}

constexpr quint64 PAK_ITEM_SIZE = 64;

// Packs of Git start with the same letters.
[[nodiscard]] bool IsPak(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    bool isPak = false;
    if(head.size() == static_cast<qsizetype>(HEADER_SIZE) && head.startsWith("PACK"))
    {
        NByteParser parser(head);
        parser.Skip(sizeof(quint32));
        const quint64 offset = parser.ReadLe32();
        const quint64 size = parser.ReadLe32();
        isPak = size % PAK_ITEM_SIZE == 0 && offset + size <= file.GetSize();
    }
    return isPak;
}

[[nodiscard]] NArchiveReaderPtr OpenPak(const NFileReaderPtr& file)
{
    constexpr quint64 NAME_SIZE = 56;
    NByteParser header(file->ReadBlock(4, HEADER_SIZE - 4));
    const quint64 offset = header.ReadLe32();
    const quint64 size = header.ReadLe32();
    NByteParser list(file->ReadBlock(offset, size));
    auto reader = std::make_unique<NPackedReader>();
    while(list.GetLeft() >= PAK_ITEM_SIZE)
    {
        const QByteArray name = NGamePack::ReadName(list, NAME_SIZE);
        const quint64 start = list.ReadLe32();
        const quint64 length = list.ReadLe32();
        NGamePack::AddStored(*reader, file, NGamePack::CleanPath(name), { start, length });
    }
    return reader;
}

// Doom has a flat list. Empty items mark levels and groups, which become folders here.
[[nodiscard]] NArchiveReaderPtr OpenDoomWad(const NFileReaderPtr& file)
{
    constexpr quint64 ITEM_SIZE = 16;
    constexpr quint64 NAME_SIZE = 8;
    const QByteArray start = QByteArrayLiteral("_START");
    const QByteArray end = QByteArrayLiteral("_END");
    struct NLump
    {
        QByteArray name;
        NExtent data;
    };
    NByteParser header(file->ReadBlock(4, HEADER_SIZE - 4));
    const quint64 count = header.ReadLe32();
    const quint64 offset = header.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, file->GetSize());
    NByteParser list(file->ReadBlock(offset, count * ITEM_SIZE));
    std::vector<NLump> lumps;
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 position = list.ReadLe32();
        const quint64 size = list.ReadLe32();
        lumps.push_back({ NGamePack::ReadName(list, NAME_SIZE), { position, size } });
    }
    auto reader = std::make_unique<NPackedReader>();
    QStringList groups;
    QString level;
    for(size_t index = 0; index < lumps.size(); index++)
    {
        const NLump& lump = lumps[index];
        const QString name = NProgramFile::CleanName(QString::fromLatin1(lump.name));
        const bool isLevel = index + 1 < lumps.size() && (lumps[index + 1].name == "THINGS" || lumps[index + 1].name == "TEXTMAP");
        if(isLevel)
        {
            level = name;
        }
        else if(!IsLevelLump(lump.name))
        {
            level.clear();
        }
        if(lump.data.size == 0 && lump.name.endsWith(start))
        {
            groups.push_back(name.chopped(start.size()));
            continue;
        }
        if(lump.data.size == 0 && lump.name.endsWith(end) && !groups.isEmpty())
        {
            groups.pop_back();
            continue;
        }
        if(lump.data.size == 0)
        {
            continue;
        }
        QStringList path = groups;
        if(!level.isEmpty())
        {
            path.push_back(level);
        }
        const QString suffix = lump.data.offset <= file->GetSize() ? NProgramFile::GuessSuffix(*file, lump.data) : QStringLiteral("bin");
        path.push_back(name + QLatin1Char('.') + (suffix == QLatin1StringView("bin") ? QStringLiteral("lmp") : suffix));
        NGamePack::AddStored(*reader, file, path.join(QLatin1Char('/')), lump.data);
    }
    return reader;
}

[[nodiscard]] NArchiveReaderPtr OpenTextureWad(const NFileReaderPtr& file)
{
    constexpr quint64 ITEM_SIZE = 32;
    constexpr quint64 NAME_SIZE = 16;
    NByteParser header(file->ReadBlock(4, HEADER_SIZE - 4));
    const quint64 count = header.ReadLe32();
    const quint64 offset = header.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, file->GetSize());
    NByteParser list(file->ReadBlock(offset, count * ITEM_SIZE));
    auto reader = std::make_unique<NPackedReader>();
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 position = list.ReadLe32();
        const quint64 size = list.ReadLe32();
        list.Skip(4);
        const quint8 kind = list.ReadU8();
        const quint8 packing = list.ReadU8();
        list.Skip(2);
        const QString name = NProgramFile::CleanName(QString::fromLatin1(NGamePack::ReadName(list, NAME_SIZE)));
        if(packing != 0)
        {
            reader->SetListError(NArchiveError(NArchiveErrorKind::UNSUPPORTED, QStringLiteral("WAD LZSS")));
            continue;
        }
        constexpr quint8 QUAKE_TEXTURE = 0x44;
        constexpr quint8 HALF_LIFE_TEXTURE = 0x43;
        const bool isTexture = kind == QUAKE_TEXTURE || kind == HALF_LIFE_TEXTURE;
        NGamePack::AddStored(*reader, file, name + (isTexture ? QStringLiteral(".mip") : QStringLiteral(".lmp")), { position, size });
    }
    return reader;
}

}

QStringList NQuakeFormat::GetSuffixes() const
{
    return { QStringLiteral("pak"), QStringLiteral("wad") };
}

bool NQuakeFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(0, 4);
    const bool isMatch = file.GetSize() >= HEADER_SIZE && (IsPak(file) || magic == "IWAD" || magic == "PWAD" || magic == "WAD2" || magic == "WAD3");
    return isMatch;
}

NArchiveReaderPtr NQuakeFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray magic = file->Peek(0, 4);
    NArchiveReaderPtr reader;
    if(magic == "PACK")
    {
        reader = OpenPak(file);
    }
    else if(magic.endsWith("WAD"))
    {
        reader = OpenDoomWad(file);
    }
    else
    {
        reader = OpenTextureWad(file);
    }
    return reader;
}

}
