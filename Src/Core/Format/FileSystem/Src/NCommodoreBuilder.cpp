#include "NCommodoreBuilder.h"

#include <QSet>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype NAME_SIZE = 16;
constexpr char FILLER = '\xA0';
constexpr qsizetype ENTRY_SIZE = 32;
constexpr int SIDE_TRACKS = 35;
constexpr int SECOND_HEADER = 53; // the track for the second side of a 1571 disk

using NDrive = NCommodoreVolume::NDrive;

}

NCommodoreBuilder::NCommodoreBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : job(job)
    , input(input)
    , out(out)
    , drive(job.suffix == QStringLiteral("d81") ? NDrive::D81 : job.suffix == QStringLiteral("d71") ? NDrive::D71
                                                                                                    : NDrive::D64)
    , headerTrack(this->drive == NDrive::D81 ? 40 : 18)
{
    qsizetype size = 0;
    for(int track = 1; track <= NCommodoreVolume::GetTrackCount(this->drive); track++)
    {
        const int sectors = NCommodoreVolume::GetSectorCount(this->drive, track);
        size += sectors * static_cast<qsizetype>(NCommodoreVolume::SECTOR_SIZE);
        const bool isReserved = track == this->headerTrack || (this->drive == NDrive::D71 && track == SECOND_HEADER);
        this->used.emplace_back(static_cast<size_t>(sectors), isReserved);
    }
    this->disk = QByteArray(size, '\0');
}

void NCommodoreBuilder::Write()
{
    QSet<QString> names;
    for(const NPackItem& item : this->job.GetFiles())
    {
        const QString name = item.path.section(QLatin1Char('/'), -1);
        if(names.contains(name))
        {
            ThrowUnsupported(item.path);
        }
        names.insert(name);
        AddFile(item, name);
    }
    AddList();
    AddHeader();
    this->out.Write(this->disk);
}

void NCommodoreBuilder::AddFile(const NPackItem& item, const QString& name)
{
    constexpr std::array<QLatin1StringView, 4> TYPES{ QLatin1StringView("del"), QLatin1StringView("seq"), QLatin1StringView("prg"), QLatin1StringView("usr") };
    constexpr quint8 IS_CLOSED = 0x80;
    constexpr quint8 PROGRAM = 2;
    const QString suffix = name.section(QLatin1Char('.'), -1).toLower();
    const auto type = std::ranges::find(TYPES, suffix);
    const bool hasType = type != TYPES.end() && name.contains(QLatin1Char('.'));
    const std::optional<QByteArray> letters = NCommodoreVolume::EncodeName(hasType ? name.chopped(suffix.size() + 1) : name);
    if(!letters || letters->size() > NAME_SIZE || letters->isEmpty())
    {
        ThrowUnsupported(QStringLiteral("Commodore: ") + item.path);
    }
    const QByteArray data = this->input.Read(item, static_cast<quint64>(this->disk.size()));
    const qsizetype dataSize = static_cast<qsizetype>(NCommodoreVolume::DATA_SIZE);
    const qsizetype count = std::max<qsizetype>((data.size() + dataSize - 1) / dataSize, 1);
    std::vector<NPlace> places;
    for(qsizetype index = 0; index < count; index++)
    {
        places.push_back(TakeSector());
    }
    for(qsizetype index = 0; index < count; index++)
    {
        quint8* const sector = GetSector(places[static_cast<size_t>(index)]);
        const QByteArrayView part = QByteArrayView(data).sliced(index * dataSize, std::min(dataSize, data.size() - index * dataSize));
        const bool isLast = index + 1 == count;
        sector[0] = isLast ? 0 : static_cast<quint8>(places[static_cast<size_t>(index) + 1].track);
        sector[1] = static_cast<quint8>(isLast ? part.size() + 1 : places[static_cast<size_t>(index) + 1].sector);
        std::memcpy(sector + 2, part.data(), static_cast<size_t>(part.size()));
    }
    QByteArray entry(ENTRY_SIZE, '\0');
    entry[2] = static_cast<char>((hasType ? static_cast<quint8>(type - TYPES.begin()) : PROGRAM) | IS_CLOSED);
    entry[3] = static_cast<char>(places.front().track);
    entry[4] = static_cast<char>(places.front().sector);
    entry.replace(5, NAME_SIZE, letters->leftJustified(NAME_SIZE, FILLER));
    entry[30] = static_cast<char>(count);
    entry[31] = static_cast<char>(count >> 8);
    this->entries.push_back(entry);
}

NCommodoreBuilder::NPlace NCommodoreBuilder::TakeSector()
{
    // The computer needs some time between two sectors of a file, while the disk goes on.
    const int step = this->drive == NDrive::D81 ? 1 : this->drive == NDrive::D71 ? 6
                                                                                 : 10;
    const int trackCount = NCommodoreVolume::GetTrackCount(this->drive);
    for(int distance = 0; distance < trackCount; distance++)
    {
        for(const int track : { this->headerTrack - distance, this->headerTrack + distance })
        {
            if(track < 1 || track > trackCount)
            {
                continue;
            }
            std::vector<bool>& sectors = this->used[static_cast<size_t>(track) - 1];
            const int count = static_cast<int>(sectors.size());
            int sector = this->last.track == track ? (this->last.sector + step) % count : 0;
            for(int tried = 0; tried < count; tried++)
            {
                if(!sectors[static_cast<size_t>(sector)])
                {
                    sectors[static_cast<size_t>(sector)] = true;
                    this->last = { track, sector };
                    return this->last;
                }
                sector = (sector + 1) % count;
            }
        }
    }
    throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
}

void NCommodoreBuilder::AddList()
{
    constexpr size_t SECTOR_ENTRIES = 8;
    const bool isLarge = this->drive == NDrive::D81;
    const int sectorCount = NCommodoreVolume::GetSectorCount(this->drive, this->headerTrack);
    std::vector<int> sectors;
    if(isLarge)
    {
        for(int sector = 3; sector < sectorCount; sector++)
        {
            sectors.push_back(sector);
        }
    }
    else
    {
        // In steps of three
        for(const int start : { 1, 2, 3 })
        {
            for(int sector = start; sector < sectorCount; sector += 3)
            {
                sectors.push_back(sector);
            }
        }
    }
    const size_t count = std::max<size_t>((this->entries.size() + SECTOR_ENTRIES - 1) / SECTOR_ENTRIES, 1);
    if(count > sectors.size())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    std::vector<bool>& track = this->used[static_cast<size_t>(this->headerTrack) - 1];
    std::fill(track.begin(), track.end(), false);
    for(int sector = 0; sector < (isLarge ? 3 : 1); sector++)
    {
        track[static_cast<size_t>(sector)] = true;
    }
    for(size_t index = 0; index < count; index++)
    {
        constexpr quint8 LAST_BYTE = 0xFF;
        track[static_cast<size_t>(sectors[index])] = true;
        quint8* const sector = GetSector({ this->headerTrack, sectors[index] });
        for(size_t item = 0; item < SECTOR_ENTRIES && index * SECTOR_ENTRIES + item < this->entries.size(); item++)
        {
            std::ranges::copy(this->entries[index * SECTOR_ENTRIES + item], sector + item * ENTRY_SIZE);
        }
        const bool isLast = index + 1 == count;
        sector[0] = isLast ? 0 : static_cast<quint8>(this->headerTrack);
        sector[1] = isLast ? LAST_BYTE : static_cast<quint8>(sectors[index + 1]);
    }
}

void NCommodoreBuilder::AddHeader()
{
    const QByteArray name = QByteArrayLiteral("NOADZIP").leftJustified(NAME_SIZE, FILLER);
    const QByteArray id = QByteArrayLiteral("NZ");
    quint8* const header = GetSector({ this->headerTrack, 0 });
    const auto copy = [](quint8* const place, const QByteArray& text)
    {
        std::ranges::copy(text, place);
    };
    const int trackCount = NCommodoreVolume::GetTrackCount(this->drive);
    header[0] = static_cast<quint8>(this->headerTrack);
    if(this->drive != NDrive::D81)
    {
        constexpr quint8 HAS_TWO_SIDES = 0x80;
        header[1] = 1;
        header[2] = 'A';
        header[3] = this->drive == NDrive::D71 ? HAS_TWO_SIDES : 0;
        copy(header + 144, name + QByteArray(2, FILLER) + id + FILLER + QByteArrayLiteral("2A") + QByteArray(4, FILLER));
        for(int track = 1; track <= trackCount; track++)
        {
            if(track <= SIDE_TRACKS)
            {
                WriteFree(header + 4 * track, header + 4 * track + 1, track);
            }
            else
            {
                // The bits of the second side have their own sector.
                const int index = track - SIDE_TRACKS - 1;
                WriteFree(header + 221 + index, GetSector({ SECOND_HEADER, 0 }) + 3 * index, track);
            }
        }
        return;
    }
    header[1] = 3;
    header[2] = 'D';
    copy(header + 4, name + QByteArray(2, FILLER) + id + FILLER + QByteArrayLiteral("3D") + QByteArray(2, FILLER));
    constexpr int HALF = 40;
    for(const int part : { 0, 1 })
    {
        constexpr quint8 CHECKS_DATA = 0xC0;
        constexpr quint8 LAST_BYTE = 0xFF;
        quint8* const map = GetSector({ this->headerTrack, 1 + part });
        map[0] = part == 0 ? static_cast<quint8>(this->headerTrack) : 0;
        map[1] = part == 0 ? 2 : LAST_BYTE;
        map[2] = 'D';
        map[3] = static_cast<quint8>(~'D');
        copy(map + 4, id);
        map[6] = CHECKS_DATA;
        for(int index = 0; index < HALF; index++)
        {
            WriteFree(map + 16 + 6 * index, map + 17 + 6 * index, part * HALF + index + 1);
        }
    }
}

quint8* NCommodoreBuilder::GetSector(const NPlace& place)
{
    const quint64 offset = NCommodoreVolume::GetOffset(this->drive, place.track, place.sector, static_cast<quint64>(this->disk.size()));
    return reinterpret_cast<quint8*>(this->disk.data()) + offset;
}

void NCommodoreBuilder::WriteFree(quint8* const count, quint8* const bits, const int track) const
{
    const std::vector<bool>& sectors = this->used[static_cast<size_t>(track) - 1];
    *count = static_cast<quint8>(std::ranges::count(sectors, false));
    for(size_t sector = 0; sector < sectors.size(); sector++)
    {
        bits[sector / 8] = static_cast<quint8>(bits[sector / 8] | (sectors[sector] ? 0 : 1 << sector % 8));
    }
}

}
