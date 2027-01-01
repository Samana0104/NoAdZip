#include "NQuakeWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HEADER_SIZE = 12;
constexpr QLatin1StringView KIND{ "kind" };

[[nodiscard]] QByteArray MakeLumpName(const NPackItem& item, qsizetype maxSize)
{
    const QString name = item.path.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), 0, 0);
    const QByteArray bytes = name.toUtf8();
    if(bytes.size() > maxSize || bytes.isEmpty())
    {
        ThrowUnsupported(item.path);
    }
    const QByteArray padded = NPackField::Pad(bytes, maxSize);
    return padded;
}

// Doom knows its levels by the order of their parts, which start behind an empty item with the name of the level.
[[nodiscard]] int GetLevelOrder(const QByteArray& name)
{
    static constexpr std::array ORDER{ "TEXTMAP", "THINGS", "LINEDEFS", "SIDEDEFS", "VERTEXES", "SEGS", "SSECTORS", "NODES", "SECTORS", "REJECT", "BLOCKMAP", "BEHAVIOR",
                                       "SCRIPTS", "ZNODES", "DIALOGUE", "ENDMAP" };
    const auto found = std::ranges::find(ORDER, QByteArray(name.constData()), [](const char* known)
                                         {
                                             return QByteArray(known);
                                         });
    return static_cast<int>(found - ORDER.begin());
}

class NWadBuilder final
{
public:
    explicit NWadBuilder(bool isDoom)
        : isDoom(isDoom)
    {
    }

    void AddFiles(const QList<NPackItem>& files)
    {
        // Files of a folder stay together. The order in the pack matters for some files, so it is kept otherwise.
        std::vector<QString> folders;
        std::map<QString, std::vector<NPackItem>> groups;
        for(const NPackItem& file : files)
        {
            const QString folder = file.path.section(QLatin1Char('/'), 0, -2);
            if(!groups.contains(folder))
            {
                folders.push_back(folder);
            }
            groups[folder].push_back(file);
        }
        for(const QString& folder : folders)
        {
            AddFolder(folder, groups[folder]);
        }
    }

    void Write(const QByteArray& magic, const NPackInput& input, NByteSink& out)
    {
        NByteBuilder header;
        header.AddBytes(magic);
        header.AddLe(this->count);
        header.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + this->data.GetSize()));
        out.Write(header.GetBytes());
        this->data.Write(input, out);
        out.Write(this->list.GetBytes());
    }

private:
    void AddFolder(const QString& folder, std::vector<NPackItem>& files)
    {
        constexpr qsizetype NAME_SIZE = 8;
        if(folder.isEmpty() || !this->isDoom)
        {
            AddLumps(files);
            return;
        }
        const QString name = folder.section(QLatin1Char('/'), -1);
        const bool isLevel = std::ranges::any_of(files, [](const NPackItem& file)
                                                 {
                                                     const QString part = file.path.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), 0, 0);
                                                     return part == QLatin1StringView("THINGS") || part == QLatin1StringView("TEXTMAP");
                                                 });
        // Groups can be in groups, but levels stand alone.
        QStringList groups = folder.split(QLatin1Char('/'));
        if(isLevel)
        {
            groups.pop_back();
            std::ranges::stable_sort(files, {}, [](const NPackItem& file)
                                     {
                                         const int order = GetLevelOrder(MakeLumpName(file, NAME_SIZE));
                                         return order;
                                     });
        }
        for(const QString& group : groups)
        {
            AddMarker(group + QStringLiteral("_START"));
        }
        if(isLevel)
        {
            AddMarker(name);
        }
        AddLumps(files);
        std::ranges::reverse(groups);
        for(const QString& group : groups)
        {
            AddMarker(group + QStringLiteral("_END"));
        }
    }

    void AddMarker(const QString& name)
    {
        AddLump(NPackItem::Make(name, {}));
    }

    void AddLumps(const std::vector<NPackItem>& files)
    {
        for(const NPackItem& file : files)
        {
            AddLump(file);
        }
    }

    void AddLump(const NPackItem& file)
    {
        constexpr qsizetype DOOM_NAME_SIZE = 8;
        constexpr qsizetype TEXTURE_NAME_SIZE = 16;
        constexpr quint8 PICTURE = 0x42;
        constexpr quint8 TEXTURE = 0x43; // Half-Life has them only with colors of their own
        const quint32 offset = NPackField::Fit<quint32>(HEADER_SIZE + this->data.GetSize());
        const quint32 size = NPackField::Fit<quint32>(file.size);
        this->data.AddFile(file);
        this->data.Align(4);
        this->count++;
        this->list.AddLe(offset);
        this->list.AddLe(size);
        if(this->isDoom)
        {
            this->list.AddBytes(MakeLumpName(file, DOOM_NAME_SIZE));
            return;
        }
        this->list.AddLe(size);
        this->list.AddU8(file.path.endsWith(QLatin1StringView(".mip"), Qt::CaseInsensitive) ? TEXTURE : PICTURE);
        this->list.AddU8(0); // not packed
        this->list.AddLe(quint16{ 0 });
        this->list.AddBytes(MakeLumpName(file, TEXTURE_NAME_SIZE));
    }

    bool isDoom;
    quint32 count = 0;
    NPackLayout data;
    NByteBuilder list;
};

}

QStringList NQuakeWriter::GetSuffixes() const
{
    return { QStringLiteral("wad") };
}

QList<NPackSlot> NQuakeWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    // PWAD changes a game, and IWAD is a whole game. The others are for the textures of Quake and Half-Life.
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { KIND, NSlotKind::CHOICE, {}, true, { QStringLiteral("PWAD"), QStringLiteral("IWAD"), QStringLiteral("WAD2"), QStringLiteral("WAD3") }, QStringLiteral("PWAD") },
    };
}

bool NQuakeWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NQuakeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QByteArray magic = job.values.value(KIND).toLatin1();
    NWadBuilder builder(magic.endsWith("WAD"));
    builder.AddFiles(job.GetFiles());
    builder.Write(magic, input, out);
}

void NQuakeWriter::WritePak(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr qsizetype NAME_SIZE = 56;
    NPackLayout data;
    NByteBuilder list;
    for(const NPackItem& file : job.GetFiles())
    {
        list.AddBytes(NPackField::Pad(NPackField::GetPath(file, '/', NAME_SIZE - 1), NAME_SIZE));
        list.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + data.GetSize()));
        list.AddLe(NPackField::Fit<quint32>(file.size));
        data.AddFile(file);
    }
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("PACK"));
    header.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + data.GetSize()));
    header.AddLe(static_cast<quint32>(list.GetBytes().size()));
    out.Write(header.GetBytes());
    data.Write(input, out);
    out.Write(list.GetBytes());
}

}
