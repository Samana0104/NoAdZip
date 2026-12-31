#include "NDiscTracks.h"

#include "NByteBuilder.h"
#include "NCdSector.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NIsoParser.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"
#include "NNestedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SHORT_SIZE = 2336;

using NTracks = std::shared_ptr<const std::vector<NDiscTrack>>;

[[nodiscard]] QString GetTrackName(const NDiscTrack& track)
{
    const QString name = QStringLiteral("track-%1").arg(track.number, 2, 10, QLatin1Char('0'));
    return name;
}

// Reads the same part of each sector: all of it, or only the data. Sectors that are not in the image are zero.
[[nodiscard]] NFileReaderPtr MakeView(const NFileReaderPtr& file, const NTracks& tracks, quint64 firstSector, bool isWhole)
{
    const quint64 unit = isWhole ? NCdSector::SIZE : NCdSector::DATA_SIZE;
    const quint64 sectorCount = tracks->back().start + tracks->back().count;
    const auto read = [file, tracks, firstSector, isWhole, unit](quint64 offset, quint8* out, size_t wanted)
    {
        constexpr quint64 MAX_COUNT = 64; // sectors that are read at once
        // The file system counts from the start of the disc, but looks for its own start at the beginning of the image.
        const quint64 inside = offset / unit;
        const quint64 sector = inside < firstSector ? inside + firstSector : inside;
        const quint64 skipped = offset % unit;
        const auto track = std::ranges::find_if(*tracks, [sector](const NDiscTrack& candidate)
                                                {
                                                    return sector >= candidate.start && sector < candidate.start + candidate.count;
                                                });
        if(track == tracks->end() || track->sectorSize > track->step)
        {
            const size_t count = static_cast<size_t>(std::min<quint64>(wanted, unit - skipped));
            std::fill_n(out, count, quint8{ 0 });
            return count;
        }
        const quint64 limit = std::min(track->start + track->count, inside < firstSector ? 2 * firstSector : track->start + track->count);
        const quint64 count = std::min({ (skipped + wanted + unit - 1) / unit, limit - sector, MAX_COUNT });
        std::vector<quint8> sectors(static_cast<size_t>(count * track->step));
        const size_t available = file->ReadAt(track->offset + (sector - track->start) * track->step, sectors.data(), sectors.size());
        size_t done = 0;
        std::array<quint8, NCdSector::SIZE> whole{};
        for(size_t index = 0; index < count && done < wanted; index++)
        {
            const std::span<const quint8> stored = std::span(sectors).subspan(index * track->step, track->sectorSize);
            if(index * track->step + track->sectorSize > available)
            {
                break;
            }
            size_t start = 0;
            if(track->sectorSize == NCdSector::SIZE)
            {
                std::ranges::copy(stored, whole.begin());
                start = NCdSector::GetDataStart(whole);
            }
            else if(track->sectorSize == SHORT_SIZE)
            {
                constexpr size_t HEADER_SIZE = NCdSector::SIZE - SHORT_SIZE;
                constexpr quint8 MODE = 2;
                std::ranges::copy(NCdSector::SYNC, whole.begin());
                whole[NCdSector::MODE_START] = MODE;
                std::ranges::copy(stored, whole.begin() + HEADER_SIZE);
                start = NCdSector::GetDataStart(whole);
            }
            else
            {
                std::ranges::copy(stored.first(std::min(stored.size(), whole.size())), whole.begin());
            }
            const size_t from = (isWhole ? 0 : start) + (index == 0 ? static_cast<size_t>(skipped) : 0);
            const size_t size = std::min<size_t>(static_cast<size_t>(unit) - (index == 0 ? static_cast<size_t>(skipped) : 0), wanted - done);
            std::copy_n(whole.begin() + static_cast<ptrdiff_t>(from), size, out + done);
            done += size;
        }
        return done;
    };
    const auto view = std::make_shared<NFileReader>(file, sectorCount * unit, read);
    return view;
}

[[nodiscard]] QByteArray MakeWavHeader(quint32 size)
{
    constexpr quint32 HEADER_SIZE = 36; // without the first two fields
    constexpr quint32 FORMAT_SIZE = 16;
    constexpr quint16 PLAIN = 1;
    constexpr quint16 CHANNELS = 2;
    constexpr quint32 RATE = 44100;
    constexpr quint16 SAMPLE_SIZE = 2;
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("RIFF"));
    header.AddLe(HEADER_SIZE + size);
    header.AddBytes(QByteArrayLiteral("WAVEfmt "));
    header.AddLe(FORMAT_SIZE);
    header.AddLe(PLAIN);
    header.AddLe(CHANNELS);
    header.AddLe(RATE);
    header.AddLe(RATE * CHANNELS * SAMPLE_SIZE);
    header.AddLe(static_cast<quint16>(CHANNELS * SAMPLE_SIZE));
    header.AddLe(static_cast<quint16>(SAMPLE_SIZE * 8));
    header.AddBytes(QByteArrayLiteral("data"));
    header.AddLe(size);
    return QByteArray(reinterpret_cast<const char*>(header.GetBytes().data()), static_cast<qsizetype>(header.GetBytes().size()));
}

// The sound of a track, without what images store between the sectors
class NSoundSource final : public NByteSource
{
public:
    NSoundSource(NFileReaderPtr file, const NDiscTrack& track)
        : file(std::move(file))
        , track(track)
        , sector(track.pauseCount)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->buffer.size())
        {
            Fill();
        }
        const size_t count = std::min(size, this->buffer.size() - this->position);
        std::copy_n(this->buffer.begin() + static_cast<ptrdiff_t>(this->position), count, out);
        this->position += count;
        return count;
    }

private:
    void Fill()
    {
        constexpr quint64 MAX_COUNT = 64;
        const quint64 count = std::min(MAX_COUNT, this->track.count - this->sector);
        const QByteArray stored = this->file->ReadBlock(this->track.offset + this->sector * this->track.step, count * this->track.step);
        this->buffer.clear();
        this->position = 0;
        for(quint64 index = 0; index < count; index++)
        {
            const QByteArrayView sound = QByteArrayView(stored).sliced(static_cast<qsizetype>(index * this->track.step), NCdSector::SIZE);
            this->buffer.insert(this->buffer.end(), sound.begin(), sound.end());
        }
        if(this->track.isBigEndian)
        {
            for(size_t index = 0; index + 1 < this->buffer.size(); index += 2)
            {
                std::swap(this->buffer[index], this->buffer[index + 1]);
            }
        }
        this->sector += count;
    }

    NFileReaderPtr file;
    NDiscTrack track;
    quint64 sector;
    std::vector<quint8> buffer;
    size_t position = 0;
};

void AddSound(NPackedReader& reader, const NFileReaderPtr& file, const NDiscTrack& track)
{
    const quint64 size = (track.count - track.pauseCount) * NCdSector::SIZE;
    const QByteArray header = MakeWavHeader(static_cast<quint32>(size));
    NArchiveEntry entry;
    entry.path = GetTrackName(track) + QStringLiteral(".wav");
    entry.size = static_cast<qint64>(size) + header.size();
    const quint64 totalSize = static_cast<quint64>(entry.size);
    reader.AddFile(std::move(entry), totalSize, std::nullopt, [file, track, header, size]
                   {
                       std::vector<NStreamPart> parts(2);
                       parts[0].size = static_cast<quint64>(header.size());
                       parts[0].open = [header]
                       {
                           return std::make_unique<NMemorySource>(header);
                       };
                       parts[1].size = size;
                       parts[1].open = [file, track]
                       {
                           return std::make_unique<NSoundSource>(file, track);
                       };
                       NSourcePtr source = std::make_unique<NJoinedSource>(std::move(parts));
                       return source;
                   });
}

}

void NDiscTracks::SetEnd(NDiscTrack& track, quint64 end)
{
    if(end < track.offset || track.step == 0)
    {
        ThrowDamaged();
    }
    track.count = (end - track.offset) / track.step;
    track.pauseCount = std::min(track.pauseCount, track.count);
}

NArchiveReaderPtr NDiscTracks::Open(const NFileReaderPtr& file, std::vector<NDiscTrack> tracks)
{
    constexpr quint64 MAX_SECTORS = 100ULL * 60 * 75; // of the longest disc
    constexpr quint64 MAX_DISC_SECTORS = MAX_SECTORS * 2;
    std::erase_if(tracks, [](const NDiscTrack& track)
                  {
                      return track.count == 0;
                  });
    if(tracks.empty())
    {
        ThrowDamaged();
    }
    for(const NDiscTrack& track : tracks)
    {
        const bool isKnown = track.sectorSize == NCdSector::SIZE || (!track.isAudio && (track.sectorSize == SHORT_SIZE || track.sectorSize == NCdSector::DATA_SIZE));
        if(!isKnown || track.step < track.sectorSize || track.count > MAX_DISC_SECTORS || track.start > MAX_DISC_SECTORS || track.pauseCount > track.count)
        {
            ThrowUnsupported(QStringLiteral("CD sectors"));
        }
    }
    std::ranges::sort(tracks, {}, &NDiscTrack::start);
    const NTracks shared = std::make_shared<const std::vector<NDiscTrack>>(std::move(tracks));

    struct NVolume
    {
        NDiscTrack track;
        NFileReaderPtr view;
        NFileReaderPtr wholeView;
    };
    std::vector<NVolume> volumes;
    auto others = std::make_unique<NPackedReader>();
    const bool isDreamcast = std::ranges::any_of(*shared, [](const NDiscTrack& track)
                                                 {
                                                     return !track.isAudio && track.start == HIGH_DENSITY_START;
                                                 });
    for(const NDiscTrack& track : *shared)
    {
        if(track.isAudio)
        {
            AddSound(*others, file, track);
            continue;
        }
        const quint64 firstSector = track.start + track.pauseCount;
        const NFileReaderPtr view = MakeView(file, shared, firstSector, false);
        if(NIsoParser::IsMatch(*view))
        {
            volumes.push_back({ track, view, MakeView(file, shared, firstSector, true) });
        }
        else if(!isDreamcast || track.start < HIGH_DENSITY_START)
        {
            // Some consoles have no file system. On a Dreamcast disc, the last track belongs to the third one.
            NGamePack::AddStored(*others, MakeView(file, shared, 0, false), GetTrackName(track) + QStringLiteral(".bin"), { firstSector * NCdSector::DATA_SIZE, (track.count - track.pauseCount) * NCdSector::DATA_SIZE });
        }
    }
    auto result = std::make_unique<NNestedReader>();
    for(const NVolume& volume : volumes)
    {
        const QString prefix = volumes.size() > 1 ? GetTrackName(volume.track) + QLatin1Char('/') : QString();
        result->Add(NIsoParser(volume.view, volume.wholeView).Parse(), [prefix](const QString& path)
                    {
                        const QString newPath = prefix + path;
                        return newPath;
                    });
    }
    result->Add(std::move(others), [](const QString& path)
                {
                    return path;
                });
    return result;
}

bool NDiscTracks::IsRaw(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, NCdSector::SYNC.size());
    const QByteArray next = file.Peek(NCdSector::SIZE, NCdSector::SYNC.size());
    const QByteArrayView sync(reinterpret_cast<const char*>(NCdSector::SYNC.data()), static_cast<qsizetype>(NCdSector::SYNC.size()));
    return start == sync && next == sync;
}

}
