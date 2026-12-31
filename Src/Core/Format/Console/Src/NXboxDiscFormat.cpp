#include "NXboxDiscFormat.h"

#include <QSet>

#include "NGamePack.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 2048;
constexpr quint64 DESCRIPTOR_START = 0x10000;
constexpr QByteArrayView MAGIC{ "MICROSOFT*XBOX*MEDIA" };

// Full copies of a disc have a part with a movie before the game. Its size depends on the kind of the disc.
[[nodiscard]] std::optional<quint64> FindGame(const NFileReader& file)
{
    static constexpr std::array<quint64, 4> STARTS{ 0, 0x02080000, 0x0FD90000, 0x18300000 };
    std::optional<quint64> start;
    for(const quint64 candidate : STARTS)
    {
        if(!start && file.Peek(candidate + DESCRIPTOR_START, static_cast<size_t>(MAGIC.size())) == MAGIC)
        {
            start = candidate;
        }
    }
    return start;
}

class NXboxDiscParser final
{
public:
    NXboxDiscParser(NFileReaderPtr file, quint64 start)
        : file(std::move(file))
        , start(start)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        NByteParser descriptor(this->file->ReadBlock(this->start + DESCRIPTOR_START + static_cast<quint64>(MAGIC.size()), 2 * sizeof(quint32)));
        const quint32 sector = descriptor.ReadLe32();
        const quint32 size = descriptor.ReadLe32();
        this->folders.push_back({ sector, size, QString() });
        while(!this->folders.empty())
        {
            const NFolder folder = this->folders.back();
            this->folders.pop_back();
            ReadFolder(folder);
        }
        return std::move(this->reader);
    }

private:
    struct NFolder
    {
        quint32 sector = 0;
        quint32 size = 0;
        QString path;
    };

    // The entries of a folder are a tree, sorted by name.
    void ReadFolder(const NFolder& folder)
    {
        constexpr quint32 MAX_FOLDER_SIZE = 64 * 1024 * 1024;
        constexpr quint16 NO_ENTRY = 0xFFFF; // also fills the rest of a sector
        constexpr quint64 ENTRY_UNIT = 4;
        constexpr quint64 ENTRY_SIZE = 14;
        constexpr quint8 IS_FOLDER = 0x10;
        if(folder.size == 0)
        {
            return;
        }
        if(folder.size > MAX_FOLDER_SIZE || this->visited.contains(folder.sector))
        {
            ThrowDamaged();
        }
        this->visited.insert(folder.sector);
        NByteParser parser(this->file->ReadBlock(this->start + folder.sector * SECTOR_SIZE, folder.size));
        std::vector<quint16> places{ 0 };
        QSet<quint16> visitedPlaces;
        while(!places.empty())
        {
            const quint16 place = places.back();
            places.pop_back();
            if(visitedPlaces.contains(place))
            {
                ThrowDamaged();
            }
            visitedPlaces.insert(place);
            if(place * ENTRY_UNIT + ENTRY_SIZE > folder.size)
            {
                ThrowDamaged();
            }
            parser.Seek(place * ENTRY_UNIT);
            const quint16 left = parser.ReadLe16();
            const quint16 right = parser.ReadLe16();
            if(left == NO_ENTRY)
            {
                continue; // an empty folder
            }
            const quint32 sector = parser.ReadLe32();
            const quint32 size = parser.ReadLe32();
            const quint8 flags = parser.ReadU8();
            const quint8 nameSize = parser.ReadU8();
            const QString path = folder.path + NProgramFile::CleanName(NGamePack::CleanPath(parser.ReadBytes(nameSize)));
            for(const quint16 next : { right, left })
            {
                if(next != 0 && next != NO_ENTRY)
                {
                    places.push_back(next);
                }
            }
            if(flags & IS_FOLDER)
            {
                NArchiveEntry entry;
                entry.path = path;
                entry.isDirectory = true;
                this->reader->AddEntry(std::move(entry));
                this->folders.push_back({ sector, size, path + QLatin1Char('/') });
                continue;
            }
            NGamePack::AddStored(*this->reader, this->file, path, { size == 0 ? 0 : this->start + sector * SECTOR_SIZE, size });
        }
    }

    NFileReaderPtr file;
    quint64 start;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    std::vector<NFolder> folders;
    QSet<quint32> visited; // sectors of folders
};

}

QStringList NXboxDiscFormat::GetSuffixes() const
{
    return { QStringLiteral("xiso") };
}

bool NXboxDiscFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindGame(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NXboxDiscFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<quint64> start = FindGame(*file);
    if(!start)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NXboxDiscParser(file, *start).Parse();
    return reader;
}

}
