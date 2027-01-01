#include "NSourceFormat.h"

#include <QFile>
#include <QtEndian>

#include "NFileSource.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 VPK_MAGIC = 0x55AA1234;
constexpr quint16 IN_DIRECTORY = 0x7FFF; // the data is behind the list
constexpr QLatin1StringView DIRECTORY_SUFFIX{ "_dir.vpk" };

[[nodiscard]] QString MakePath(const QByteArray& folder, const QByteArray& name, const QByteArray& suffix)
{
    // A space stands for an empty text.
    const QByteArray start = folder == " " ? QByteArray() : folder + '/';
    const QByteArray end = suffix == " " ? QByteArray() : '.' + suffix;
    const QString path = NGamePack::CleanPath(start + name + end);
    return path;
}

// Reads the list of a pack. The data can be in other files: "pak01_dir.vpk" is the list for "pak01_000.vpk" and so on.
class NVpkParser final
{
public:
    explicit NVpkParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 SHORT_HEADER = 12;
        constexpr quint64 LONG_HEADER = 28;
        NByteParser header(this->file->ReadBlock(4, SHORT_HEADER - 4));
        const quint32 version = header.ReadLe32();
        const quint64 listSize = header.ReadLe32();
        if(version != 1 && version != 2)
        {
            ThrowUnsupported(QStringLiteral("VPK %1").arg(version));
        }
        const quint64 listStart = version == 1 ? SHORT_HEADER : LONG_HEADER;
        this->dataStart = listStart + listSize;
        NByteParser list(this->file->ReadBlock(listStart, listSize));
        for(QByteArray suffix = list.ReadCString(); !suffix.isEmpty(); suffix = list.ReadCString())
        {
            for(QByteArray folder = list.ReadCString(); !folder.isEmpty(); folder = list.ReadCString())
            {
                for(QByteArray name = list.ReadCString(); !name.isEmpty(); name = list.ReadCString())
                {
                    AddItem(list, MakePath(folder, name, suffix));
                }
            }
        }
        return std::move(this->reader);
    }

private:
    void AddItem(NByteParser& list, const QString& path)
    {
        const quint32 crc = list.ReadLe32();
        const quint16 startSize = list.ReadLe16();
        const quint16 part = list.ReadLe16();
        const quint64 offset = list.ReadLe32();
        const quint64 size = list.ReadLe32();
        list.Skip(2);
        const QByteArray start = list.ReadBytes(startSize);
        NExtent data{ 0, size };
        if(size > 0)
        {
            const std::optional<NExtent> place = FindPart(part);
            if(!place)
            {
                this->reader->SetListError(NArchiveError(NArchiveErrorKind::MISSING_VOLUME, GetPartPath(part)));
                return;
            }
            if(offset > place->size || size > place->size - offset)
            {
                ThrowDamaged();
            }
            data.offset = place->offset + offset;
        }
        NArchiveEntry entry;
        entry.path = path;
        entry.size = static_cast<qint64>(startSize + size);
        this->reader->AddFile(std::move(entry), startSize + size, crc, [source = this->file, start, data]
                              {
                                  std::vector<NStreamPart> parts;
                                  parts.push_back({ [start]
                                                    {
                                                        NSourcePtr part = std::make_unique<NMemorySource>(start);
                                                        return part;
                                                    },
                                                    static_cast<quint64>(start.size()), std::nullopt });
                                  parts.push_back({ [source, data]
                                                    {
                                                        NSourcePtr part = std::make_unique<NFileSource>(source, data.offset, data.size);
                                                        return part;
                                                    },
                                                    data.size, std::nullopt });
                                  NSourcePtr result = std::make_unique<NJoinedSource>(std::move(parts));
                                  return result;
                              });
    }

    [[nodiscard]] QString GetPartPath(quint16 part) const
    {
        const QString base = this->file->GetPath();
        const qsizetype size = base.endsWith(DIRECTORY_SUFFIX, Qt::CaseInsensitive) ? DIRECTORY_SUFFIX.size() : 0;
        const QString path = base.chopped(size) + QStringLiteral("_%1.vpk").arg(part, 3, 10, QLatin1Char('0'));
        return path;
    }

    // Returns where a part lies in the joined file, or nothing if the part does not exist.
    [[nodiscard]] std::optional<NExtent> FindPart(quint16 part)
    {
        if(part == IN_DIRECTORY)
        {
            return NExtent{ this->dataStart, this->directorySize - std::min(this->directorySize, this->dataStart) };
        }
        const auto known = this->places.find(part);
        if(known != this->places.end())
        {
            return known->second;
        }
        std::optional<NExtent> place;
        const QString path = GetPartPath(part);
        if(QFile::exists(path))
        {
            const quint64 start = this->file->GetSize();
            this->file->AddPart(path);
            place = NExtent{ start, this->file->GetSize() - start };
        }
        this->places.emplace(part, place);
        return place;
    }

    NFileReaderPtr file;
    quint64 directorySize = this->file->GetSize();
    quint64 dataStart = 0;
    std::map<quint16, std::optional<NExtent>> places;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

[[nodiscard]] NArchiveReaderPtr OpenAddon(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_LIST_SIZE = 64ULL * 1024 * 1024;
    constexpr quint64 FIXED_SIZE = 16; // the author and the time
    struct NItem
    {
        QByteArray name;
        quint64 size;
        quint32 crc;
    };
    NByteParser list(file->ReadBlock(0, std::min(file->GetSize(), MAX_LIST_SIZE)));
    list.Skip(4);
    const quint8 version = list.ReadU8();
    list.Skip(FIXED_SIZE);
    if(version > 1)
    {
        while(!list.ReadCString().isEmpty())
        {
            // needed content, which nothing uses
        }
    }
    const QByteArray title = list.ReadCString();
    const QByteArray description = list.ReadCString();
    const QByteArray author = list.ReadCString();
    list.Skip(4);
    std::vector<NItem> items;
    while(list.ReadLe32() != 0)
    {
        const QByteArray name = list.ReadCString();
        const quint64 size = list.ReadLe64();
        items.push_back({ name, size, list.ReadLe32() });
    }
    auto reader = std::make_unique<NPackedReader>();
    NGamePack::AddText(*reader, QStringLiteral("addon-info.txt"), title + '\n' + author + '\n' + description + '\n');
    quint64 position = list.GetPos();
    for(const NItem& item : items)
    {
        // Some tools do not calculate the checksum.
        const std::optional<quint32> crc = item.crc != 0 ? std::optional(item.crc) : std::nullopt;
        NGamePack::AddStored(*reader, file, NGamePack::CleanPath(item.name), { position, item.size }, crc);
        position += item.size;
    }
    return reader;
}

[[nodiscard]] bool IsVpk(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, sizeof(quint32));
    const bool isVpk = head.size() == sizeof(quint32) && qFromLittleEndian<quint32>(head.constData()) == VPK_MAGIC;
    return isVpk;
}

}

QStringList NSourceFormat::GetSuffixes() const
{
    return { QStringLiteral("vpk"), QStringLiteral("gma") };
}

bool NSourceFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsVpk(file) || file.Peek(0, 4) == "GMAD";
    return isMatch;
}

NArchiveReaderPtr NSourceFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = IsVpk(*file) ? NVpkParser(file).Parse() : OpenAddon(file);
    return reader;
}

}
