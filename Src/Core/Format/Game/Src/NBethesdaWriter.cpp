#include "NBethesdaWriter.h"

#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NFilePacker.h"
#include "NLz4Encoder.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView GAME{ "game" };
constexpr QLatin1StringView MORROWIND{ "Morrowind" };
constexpr quint32 OBLIVION_VERSION = 103;
constexpr quint32 SKYRIM_VERSION = 104;
constexpr quint32 SKYRIM_SE_VERSION = 105;

struct NGame
{
    const char* name;
    quint32 version;
};

constexpr std::array GAMES{ NGame{ "Skyrim SE, AE, VR", SKYRIM_SE_VERSION }, NGame{ "Skyrim, Fallout 3, New Vegas", SKYRIM_VERSION }, NGame{ "Oblivion", OBLIVION_VERSION } };

struct NBsaFile
{
    NPackItem item;
    QByteArray folder;
    QByteArray name;
    quint64 folderHash = 0;
    quint64 hash = 0;
    quint32 offset = 0;
    quint32 size = 0;
    bool isPacked = false;
};

[[nodiscard]] QByteArray GetGamePath(const NPackItem& item)
{
    const QByteArray path = NPackField::GetPath(item, '\\').toLower();
    return path;
}

// Games find their files by these numbers, so the lists have to be sorted by them. suffix: with the dot
[[nodiscard]] quint64 HashName(const QByteArray& name, const QByteArray& suffix)
{
    constexpr quint32 FACTOR = 0x1003F;
    const auto add = [](quint32 sum, const QByteArray& text)
    {
        for(const char letter : text)
        {
            sum = sum * FACTOR + static_cast<quint8>(letter);
        }
        return sum;
    };
    if(name.isEmpty() && suffix.isEmpty())
    {
        return 0;
    }
    quint32 low = 0;
    quint32 high = 0;
    if(!name.isEmpty())
    {
        low = static_cast<quint8>(name.back());
        low |= name.size() > 2 ? static_cast<quint32>(static_cast<quint8>(name.at(name.size() - 2))) << 8 : 0;
        low |= static_cast<quint32>(static_cast<quint8>(name.size())) << 16;
        low |= static_cast<quint32>(static_cast<quint8>(name.front())) << 24;
        high = name.size() > 3 ? add(0, name.sliced(1, name.size() - 3)) : 0;
    }
    if(suffix == ".kf")
    {
        low |= 0x80;
    }
    else if(suffix == ".nif")
    {
        low |= 0x8000;
    }
    else if(suffix == ".dds")
    {
        low |= 0x8080;
    }
    else if(suffix == ".wav")
    {
        low |= 0x80000000;
    }
    high += add(0, suffix);
    return static_cast<quint64>(high) << 32 | low;
}

// What kinds of files are in the pack
[[nodiscard]] quint32 GetContentFlags(const std::vector<NBsaFile>& files)
{
    static const std::map<QByteArray, quint32> FLAGS{
        { "nif", 0x1 }, { "dds", 0x2 }, { "xml", 0x4 }, { "wav", 0x8 }, { "mp3", 0x10 }, { "ogg", 0x10 }, { "txt", 0x20 }, { "html", 0x20 }, { "bat", 0x20 }, { "scc", 0x20 }, { "spt", 0x40 }, { "tex", 0x80 }, { "fnt", 0x80 }, { "ctl", 0x100 }
    };
    quint32 flags = 0;
    for(const NBsaFile& file : files)
    {
        const auto found = FLAGS.find(file.name.sliced(file.name.lastIndexOf('.') + 1));
        flags |= found != FLAGS.end() ? found->second : 0;
    }
    return flags;
}

// The games cannot play packed sounds.
[[nodiscard]] bool IsSound(const QByteArray& name)
{
    const bool isSound = std::ranges::any_of(std::array{ ".wav", ".xwm", ".fuz", ".mp3", ".ogg", ".lip" }, [&name](const char* suffix)
                                             {
                                                 return name.endsWith(suffix);
                                             });
    return isSound;
}

class NBsaBuilder final
{
public:
    NBsaBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out, quint32 version)
        : job(job)
        , input(input)
        , out(out)
        , version(version)
    {
    }

    void Write()
    {
        AddFiles();
        const std::vector<quint8> header = MakeHeader();
        this->out.Write(header); // The places of the files are not known yet.
        NFilePacker packer(this->input, this->out);
        for(NBsaFile& file : this->files)
        {
            AddData(packer, file);
        }
        packer.Finish();
        this->out.WriteAt(0, MakeHeader());
    }

private:
    void AddFiles()
    {
        for(const NPackItem& item : this->job.GetFiles())
        {
            const QByteArray path = GetGamePath(item);
            NBsaFile file;
            file.item = item;
            file.folder = path.first(std::max<qsizetype>(path.lastIndexOf('\\'), 0));
            file.name = path.sliced(path.lastIndexOf('\\') + 1);
            constexpr qsizetype MAX_FOLDER_SIZE = 254;
            if(file.folder.size() > MAX_FOLDER_SIZE)
            {
                ThrowUnsupported(item.path);
            }
            const qsizetype dot = file.name.lastIndexOf('.');
            file.hash = dot < 0 ? HashName(file.name, {}) : HashName(file.name.first(dot), file.name.sliced(dot));
            file.folderHash = HashName(file.folder, {});
            this->files.push_back(file);
        }
        std::ranges::sort(this->files, {}, [](const NBsaFile& file)
                          {
                              return std::tie(file.folderHash, file.folder, file.hash);
                          });
    }

    void AddData(NFilePacker& packer, NBsaFile& file)
    {
        NFilePacker::NFile data;
        if(!IsSound(file.name))
        {
            data.makeEncoder = [this]
            {
                NBlockEncoderPtr encoder;
                if(this->version == SKYRIM_SE_VERSION)
                {
                    encoder = std::make_unique<NLz4Encoder>(this->job.level);
                }
                else
                {
                    encoder = std::make_unique<NZlibEncoder>(this->job.level);
                }
                return encoder;
            };
        }
        data.begin = [this, &file](bool isPacked)
        {
            file.offset = NPackField::Fit<quint32>(this->out.GetPos());
            if(isPacked)
            {
                NByteBuilder size;
                size.AddLe(NPackField::Fit<quint32>(file.item.size));
                this->out.Write(size.GetBytes());
            }
        };
        data.end = [this, &file](const NFilePacker::NPlace& place)
        {
            constexpr quint64 MAX_SIZE = 0x3FFFFFFF; // The bits above it are flags.
            const quint64 size = this->out.GetPos() - file.offset;
            if(size > MAX_SIZE)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            file.size = static_cast<quint32>(size);
            file.isPacked = place.isPacked;
        };
        packer.Add(file.item, std::move(data));
    }

    // Everything before the data
    [[nodiscard]] std::vector<quint8> MakeHeader() const
    {
        constexpr quint32 HEADER_SIZE = 36;
        constexpr quint32 FLAGS = 0x7; // names of folders, names of files, packed
        constexpr quint32 IS_DIFFERENT = 0x40000000;
        constexpr quint64 FILE_ITEM_SIZE = 16;
        NByteBuilder names;
        std::map<std::pair<quint64, QByteArray>, quint32> folders;
        for(const NBsaFile& file : this->files)
        {
            names.AddBytes(file.name);
            names.AddU8(0);
            folders[{ file.folderHash, file.folder }]++;
        }
        quint64 folderNameSize = 0;
        for(const auto& [folder, count] : folders)
        {
            folderNameSize += static_cast<quint64>(folder.second.size()) + 1;
        }
        const quint64 folderItemSize = this->version == SKYRIM_SE_VERSION ? 24 : 16;

        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("BSA\0"));
        header.AddLe(this->version);
        header.AddLe(HEADER_SIZE);
        header.AddLe(FLAGS);
        header.AddLe(static_cast<quint32>(folders.size()));
        header.AddLe(static_cast<quint32>(this->files.size()));
        header.AddLe(static_cast<quint32>(folderNameSize));
        header.AddLe(NPackField::Fit<quint32>(names.GetBytes().size()));
        header.AddLe(GetContentFlags(this->files));
        quint64 position = HEADER_SIZE + folders.size() * folderItemSize + names.GetBytes().size(); // The games expect the size of the names in here.
        for(const auto& [folder, count] : folders)
        {
            header.AddLe(folder.first);
            header.AddLe(count);
            if(this->version == SKYRIM_SE_VERSION)
            {
                header.AddLe(quint32{ 0 });
                header.AddLe(position);
            }
            else
            {
                header.AddLe(NPackField::Fit<quint32>(position));
            }
            position += static_cast<quint64>(folder.second.size()) + 2 + count * FILE_ITEM_SIZE;
        }
        for(size_t index = 0; index < this->files.size(); index++)
        {
            const NBsaFile& file = this->files[index];
            if(index == 0 || file.folder != this->files[index - 1].folder)
            {
                header.AddU8(static_cast<quint8>(file.folder.size() + 1));
                header.AddBytes(file.folder);
                header.AddU8(0);
            }
            header.AddLe(file.hash);
            header.AddLe(file.size | (file.isPacked ? 0 : IS_DIFFERENT));
            header.AddLe(file.offset);
        }
        header.AddBytes(names.GetBytes());
        return header.GetBytes();
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    quint32 version;
    std::vector<NBsaFile> files;
};

[[nodiscard]] quint64 HashMorrowindName(const QByteArray& name)
{
    constexpr unsigned BITS = 32;
    const qsizetype half = name.size() / 2;
    quint32 low = 0;
    quint32 high = 0;
    unsigned shift = 0;
    for(qsizetype index = 0; index < half; index++)
    {
        low ^= static_cast<quint32>(static_cast<quint8>(name.at(index))) << (shift % BITS);
        shift += 8;
    }
    shift = 0;
    for(qsizetype index = half; index < name.size(); index++)
    {
        const quint32 value = static_cast<quint32>(static_cast<quint8>(name.at(index))) << (shift % BITS);
        high = std::rotr(high ^ value, static_cast<int>(value % BITS));
        shift += 8;
    }
    return static_cast<quint64>(low) << BITS | high;
}

void WriteMorrowind(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint32 VERSION = 0x100;
    constexpr quint64 ITEM_SIZE = 12; // of the lists together
    std::multimap<quint64, NPackItem> files;
    for(const NPackItem& file : job.GetFiles())
    {
        files.emplace(HashMorrowindName(GetGamePath(file)), file);
    }
    NByteBuilder items;
    NByteBuilder nameOffsets;
    NByteBuilder names;
    NByteBuilder hashes;
    NPackLayout data;
    for(const auto& [hash, file] : files)
    {
        items.AddLe(NPackField::Fit<quint32>(file.size));
        items.AddLe(NPackField::Fit<quint32>(data.GetSize()));
        nameOffsets.AddLe(NPackField::Fit<quint32>(names.GetBytes().size()));
        names.AddBytes(GetGamePath(file));
        names.AddU8(0);
        hashes.AddLe(static_cast<quint32>(hash >> 32));
        hashes.AddLe(static_cast<quint32>(hash));
        data.AddFile(file);
    }
    NByteBuilder header;
    header.AddLe(VERSION);
    header.AddLe(NPackField::Fit<quint32>(files.size() * ITEM_SIZE + names.GetBytes().size()));
    header.AddLe(static_cast<quint32>(files.size()));
    header.AddBytes(items.GetBytes());
    header.AddBytes(nameOffsets.GetBytes());
    header.AddBytes(names.GetBytes());
    header.AddBytes(hashes.GetBytes());
    out.Write(header.GetBytes());
    data.Write(input, out);
}

// The checksum of a name, which starts with 0 and is not inverted at the end
[[nodiscard]] quint32 HashBa2Name(const QByteArray& name)
{
    constexpr quint32 START = 0xFFFFFFFF;
    const quint32 hash = ~NCrc32::Update(START, reinterpret_cast<const quint8*>(name.constData()), static_cast<size_t>(name.size()));
    return hash;
}

void WriteBa2(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint64 HEADER_SIZE = 24;
    constexpr quint64 ITEM_SIZE = 36;
    constexpr quint32 VERSION = 1;
    constexpr quint32 FLAGS = 0x00100100;
    constexpr quint32 ITEM_END = 0xBAADF00D;
    constexpr qsizetype SUFFIX_SIZE = 4;
    const QList<NPackItem> files = job.GetFiles();
    std::vector<NFilePacker::NPlace> places(static_cast<size_t>(files.size()));
    out.Write(std::vector<quint8>(static_cast<size_t>(HEADER_SIZE + ITEM_SIZE * places.size())));
    NFilePacker packer(input, out);
    for(size_t index = 0; index < places.size(); index++)
    {
        NFilePacker::NFile data;
        const NPackItem& file = files.at(static_cast<qsizetype>(index));
        if(!IsSound(file.path.toLatin1().toLower()))
        {
            data.makeEncoder = [level = job.level]
            {
                NBlockEncoderPtr encoder = std::make_unique<NZlibEncoder>(level);
                return encoder;
            };
        }
        data.end = [&target = places[index]](const NFilePacker::NPlace& place)
        {
            target = place;
        };
        packer.Add(file, std::move(data));
    }
    packer.Finish();
    const quint64 namesStart = out.GetPos();
    NByteBuilder header;
    NByteBuilder names;
    header.AddBytes(QByteArrayLiteral("BTDX"));
    header.AddLe(VERSION);
    header.AddBytes(QByteArrayLiteral("GNRL"));
    header.AddLe(static_cast<quint32>(places.size()));
    header.AddLe(namesStart);
    for(size_t index = 0; index < places.size(); index++)
    {
        const NPackItem& file = files.at(static_cast<qsizetype>(index));
        const QByteArray path = GetGamePath(file);
        const QByteArray folder = path.first(std::max<qsizetype>(path.lastIndexOf('\\'), 0));
        const QByteArray name = path.sliced(path.lastIndexOf('\\') + 1);
        const qsizetype dot = name.lastIndexOf('.');
        header.AddLe(HashBa2Name(dot < 0 ? name : name.first(dot)));
        header.AddBytes(NPackField::Pad(dot < 0 ? QByteArray() : name.sliced(dot + 1), SUFFIX_SIZE));
        header.AddLe(HashBa2Name(folder));
        header.AddLe(FLAGS);
        header.AddLe(places[index].offset);
        header.AddLe(places[index].isPacked ? NPackField::Fit<quint32>(places[index].size) : 0);
        header.AddLe(NPackField::Fit<quint32>(file.size));
        header.AddLe(ITEM_END);
        const QByteArray fullName = NPackField::GetPath(file, '/');
        names.AddLe(static_cast<quint16>(fullName.size()));
        names.AddBytes(fullName);
    }
    out.Write(names.GetBytes());
    out.WriteAt(0, header.GetBytes());
}

}

QStringList NBethesdaWriter::GetSuffixes() const
{
    return { QStringLiteral("bsa"), QStringLiteral("ba2") };
}

QList<NPackSlot> NBethesdaWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places{ { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
    if(suffix == QLatin1StringView("bsa"))
    {
        QStringList games;
        for(const NGame& game : GAMES)
        {
            games.push_back(QLatin1StringView(game.name));
        }
        games.push_back(MORROWIND);
        places.push_back({ GAME, NSlotKind::CHOICE, {}, true, games, games.constFirst() });
    }
    return places;
}

bool NBethesdaWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NBethesdaWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString name = job.values.value(GAME);
    const auto game = std::ranges::find_if(GAMES, [&name](const NGame& candidate)
                                           {
                                               return name == QLatin1StringView(candidate.name);
                                           });
    if(job.suffix == QLatin1StringView("ba2"))
    {
        WriteBa2(job, input, out);
    }
    else if(game == GAMES.end())
    {
        WriteMorrowind(job, input, out);
    }
    else
    {
        NBsaBuilder(job, input, out, game->version).Write();
    }
}

}
