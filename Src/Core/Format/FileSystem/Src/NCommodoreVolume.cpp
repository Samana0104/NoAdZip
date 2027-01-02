#include "NCommodoreVolume.h"

#include <QSet>

#include "NArchiveError.h"
#include "NRunSource.h"

namespace NoAdZip
{

namespace
{

struct NImage
{
    quint64 size;
    NCommodoreVolume::NDrive drive;
};

// The second size of each pair has a byte for the state of each sector at its end. Some disks have 40 tracks or more.
constexpr std::array IMAGES{
    NImage{ 174848, NCommodoreVolume::NDrive::D64 },
    NImage{ 175531, NCommodoreVolume::NDrive::D64 },
    NImage{ 196608, NCommodoreVolume::NDrive::D64 },
    NImage{ 197376, NCommodoreVolume::NDrive::D64 },
    NImage{ 205312, NCommodoreVolume::NDrive::D64 },
    NImage{ 206114, NCommodoreVolume::NDrive::D64 },
    NImage{ 349696, NCommodoreVolume::NDrive::D71 },
    NImage{ 351062, NCommodoreVolume::NDrive::D71 },
    NImage{ 819200, NCommodoreVolume::NDrive::D81 },
    NImage{ 822400, NCommodoreVolume::NDrive::D81 },
};

constexpr int ONE_SIDE = 35; // tracks

[[nodiscard]] std::optional<NCommodoreVolume::NDrive> FindDrive(const quint64 size)
{
    const auto image = std::ranges::find(IMAGES, size, &NImage::size);
    return image == IMAGES.end() ? std::nullopt : std::optional(image->drive);
}

[[nodiscard]] int GetHeaderTrack(const NCommodoreVolume::NDrive drive)
{
    return drive == NCommodoreVolume::NDrive::D81 ? 40 : 18;
}

}

NCommodoreVolume::NCommodoreVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
    , drive(FindDrive(this->file->GetSize()).value_or(NDrive::D64))
{
}

bool NCommodoreVolume::IsMatch(const NFileReader& file)
{
    const std::optional<NDrive> drive = FindDrive(file.GetSize());
    bool isMatch = false;
    if(drive)
    {
        // The header names its version, and links to the list of files.
        const QByteArray header = file.Peek(GetOffset(*drive, GetHeaderTrack(*drive), 0, file.GetSize()), 4);
        const char version = *drive == NDrive::D81 ? 'D' : 'A';
        isMatch = header.size() == 4 && header[2] == version && header[0] == GetHeaderTrack(*drive);
    }
    return isMatch;
}

int NCommodoreVolume::GetTrackCount(const NDrive drive)
{
    return drive == NDrive::D64 ? ONE_SIDE : drive == NDrive::D71 ? 2 * ONE_SIDE
                                                                  : 80;
}

int NCommodoreVolume::GetSectorCount(const NDrive drive, int track)
{
    // The outer tracks are longer.
    constexpr int D81_SECTORS = 40;
    track = drive == NDrive::D71 && track > ONE_SIDE ? track - ONE_SIDE : track;
    return drive == NDrive::D81 ? D81_SECTORS : track <= 17 ? 21
                                            : track <= 24   ? 19
                                            : track <= 30   ? 18
                                                            : 17;
}

quint64 NCommodoreVolume::GetOffset(const NDrive drive, const int track, const int sector, const quint64 diskSize)
{
    constexpr int MAX_TRACKS = 80;
    if(track < 1 || track > MAX_TRACKS || sector < 0 || sector >= GetSectorCount(drive, track))
    {
        ThrowDamaged();
    }
    quint64 sectors = static_cast<quint64>(sector);
    for(int before = 1; before < track; before++)
    {
        sectors += static_cast<quint64>(GetSectorCount(drive, before));
    }
    if((sectors + 1) * SECTOR_SIZE > diskSize)
    {
        ThrowDamaged();
    }
    return sectors * SECTOR_SIZE;
}

QString NCommodoreVolume::DecodeName(const QByteArray& name)
{
    constexpr quint8 POUND = 0x5C;
    constexpr quint8 ARROW_UP = 0x5E;
    constexpr quint8 ARROW_LEFT = 0x5F;
    constexpr quint8 UPPER_SHIFT = 0x80;
    QString text;
    for(const char letter : name)
    {
        const quint8 byte = static_cast<quint8>(letter);
        const quint8 low = byte & static_cast<quint8>(~UPPER_SHIFT);
        if(byte >= 'A' && byte <= 'Z')
        {
            text += QLatin1Char(static_cast<char>(byte + 0x20));
        }
        else if((byte >= 0xC1 && byte <= 0xDA) || (byte >= 'a' && byte <= 'z'))
        {
            text += QLatin1Char(static_cast<char>(byte >= 0xC1 ? low : byte - 0x20));
        }
        else if(byte == POUND || byte == ARROW_UP || byte == ARROW_LEFT)
        {
            text += byte == POUND ? QChar(0xA3) : byte == ARROW_UP ? QChar(0x2191)
                                                                   : QChar(0x2190);
        }
        else
        {
            text += byte >= 0x20 && byte < 0x60 && byte != '/' ? QLatin1Char(letter) : QLatin1Char('_');
        }
    }
    return text;
}

std::optional<QByteArray> NCommodoreVolume::EncodeName(const QString& name)
{
    QByteArray bytes;
    for(const QChar letter : name)
    {
        const char16_t code = letter.unicode();
        if(code >= 'a' && code <= 'z')
        {
            bytes += static_cast<char>(code - 0x20);
        }
        else if(code >= 'A' && code <= 'Z')
        {
            bytes += static_cast<char>(code + 0x80);
        }
        else if(code >= 0x20 && code < 0x60)
        {
            bytes += static_cast<char>(code);
        }
        else if(code == 0xA3 || code == 0x2191 || code == 0x2190)
        {
            bytes += code == 0xA3 ? '\x5C' : code == 0x2191 ? '\x5E'
                                                            : '\x5F';
        }
        else
        {
            return std::nullopt;
        }
    }
    return bytes;
}

quint64 NCommodoreVolume::GetRoot() const
{
    return 0;
}

std::optional<NVolume::NNode> NCommodoreVolume::ReadNode(const quint64 id)
{
    NNode node;
    node.entry.isDirectory = id == 0;
    if(id > 0)
    {
        const NFile& item = this->files.at(id - 1);
        quint64 size = 0;
        static_cast<void>(ReadChain(item.track, item.sector, size));
        node.entry.size = static_cast<qint64>(size);
        node.hasData = true;
    }
    return node;
}

std::vector<NVolume::NName> NCommodoreVolume::ReadNames([[maybe_unused]] const quint64 id)
{
    constexpr qsizetype ENTRY_SIZE = 32;
    constexpr qsizetype NAME_SIZE = 16;
    constexpr quint8 TYPE_MASK = 7;
    constexpr std::array<QLatin1StringView, 5> TYPES{ QLatin1StringView("del"), QLatin1StringView("seq"), QLatin1StringView("prg"), QLatin1StringView("usr"), QLatin1StringView("rel") };
    std::vector<NName> names;
    quint64 size = 0;
    // The first sector of the list is always at the same place, even if the header says something else.
    for(const quint64 offset : ReadChain(GetHeaderTrack(this->drive), this->drive == NDrive::D81 ? 3 : 1, size))
    {
        const QByteArray sector = this->file->ReadBlock(offset, SECTOR_SIZE);
        for(qsizetype start = 0; start < sector.size(); start += ENTRY_SIZE)
        {
            const quint8 type = static_cast<quint8>(sector[start + 2]);
            const int track = static_cast<quint8>(sector[start + 3]);
            const int first = static_cast<quint8>(sector[start + 4]);
            if(type == 0 || (type & TYPE_MASK) >= TYPES.size() || track == 0)
            {
                continue; // deleted, or only a line in the list
            }
            QByteArray name = sector.sliced(start + 5, NAME_SIZE);
            const qsizetype end = name.indexOf('\xA0');
            name.truncate(end < 0 ? NAME_SIZE : end);
            const QString text = DecodeName(name);
            this->files.push_back({ track, first });
            names.push_back({ this->files.size(), (text.isEmpty() ? QStringLiteral("_") : text) + QLatin1Char('.') + TYPES[type & TYPE_MASK] });
        }
    }
    return names;
}

NSourcePtr NCommodoreVolume::OpenData(const quint64 id) const
{
    constexpr quint64 LINK_SIZE = SECTOR_SIZE - DATA_SIZE;
    const NFile& item = this->files.at(id - 1);
    quint64 left = 0;
    std::vector<NDataRun> runs;
    for(const quint64 offset : ReadChain(item.track, item.sector, left))
    {
        runs.push_back({ offset + LINK_SIZE, std::min(left, DATA_SIZE) });
        left -= runs.back().size;
    }
    NSourcePtr source = std::make_unique<NRunSource>(this->file, std::move(runs));
    return source;
}

// The sectors of a file. Each one starts with the place of the next. The last one has the number of its last byte there.
std::vector<quint64> NCommodoreVolume::ReadChain(int track, int sector, quint64& size) const
{
    std::vector<quint64> offsets;
    QSet<quint64> known;
    size = 0;
    while(track != 0)
    {
        const quint64 offset = GetOffset(this->drive, track, sector, this->file->GetSize());
        if(known.contains(offset))
        {
            ThrowDamaged();
        }
        known.insert(offset);
        offsets.push_back(offset);
        const QByteArray link = this->file->ReadBlock(offset, 2);
        track = static_cast<quint8>(link[0]);
        sector = static_cast<quint8>(link[1]);
        size += track != 0 ? DATA_SIZE : static_cast<quint64>(std::max(sector, 1) - 1);
    }
    return offsets;
}

}
