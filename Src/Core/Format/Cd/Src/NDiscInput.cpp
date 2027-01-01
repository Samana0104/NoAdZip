#include "NDiscInput.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NArchiveError.h"
#include "NCdSector.h"
#include "NCdText.h"
#include "NDiscTracks.h"
#include "NIsoWriter.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SONGS{ "tracks" };
constexpr QLatin1StringView IMAGE{ "discImage" };
constexpr QLatin1StringView SYSTEM{ "systemArea" };
constexpr QLatin1StringView WARNING{ "warningSound" };
constexpr QLatin1StringView TITLE{ "title" };
constexpr QLatin1StringView ARTIST{ "artist" };
constexpr quint64 MIN_TRACK_COUNT = 300; // sectors in the shortest track that is allowed
constexpr quint64 SAMPLES_IN_SECTOR = 588;
constexpr size_t MAX_TRACKS = 99;
constexpr quint64 DISC_END = 99ULL * 60 * 75;
constexpr quint64 DREAMCAST_END = 549150;

// The files of one folder, as if it was the whole disc
[[nodiscard]] QList<NPackItem> TakeFolder(QList<NPackItem>& items, const QString& folder)
{
    QList<NPackItem> taken;
    for(NPackItem item : items)
    {
        if(item.path.startsWith(folder + QLatin1Char('/')))
        {
            item.path.remove(0, folder.size() + 1);
            taken.push_back(item);
        }
    }
    items.removeIf([&folder](const NPackItem& item)
                   {
                       return item.path == folder || item.path.startsWith(folder + QLatin1Char('/'));
                   });
    return taken;
}

// The folder of a track, as this app names them
[[nodiscard]] QString FindFolder(const QList<NPackItem>& items, int number)
{
    const QRegularExpression name(QStringLiteral("^(?:track-0%1|0%1 [^/]*)$").arg(number));
    const auto found = std::ranges::find_if(items, [&name](const NPackItem& item)
                                            {
                                                return item.isDirectory && name.match(item.path).hasMatch();
                                            });
    return found == items.end() ? QString() : found->path;
}

}

class NDiscInput::NSource final : public NByteSource
{
public:
    NSource(const NDiscInput& disc, size_t first, size_t end, bool hasPauses, bool isBigEndian)
        : disc(disc)
        , index(first)
        , end(end)
        , hasPauses(hasPauses)
        , isBigEndian(isBigEndian)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->sectors.size())
        {
            Fill();
        }
        const size_t count = std::min(size, this->sectors.size() - this->position);
        std::copy_n(this->sectors.begin() + static_cast<ptrdiff_t>(this->position), count, out);
        this->position += count;
        return count;
    }

private:
    void Fill()
    {
        constexpr quint64 MAX_COUNT = 64; // sectors at once
        this->sectors.clear();
        this->position = 0;
        while(this->index < this->end && this->sectors.empty())
        {
            const NTrack& track = this->disc.tracks[this->index];
            const quint64 pause = this->hasPauses ? track.pause : 0;
            const quint64 total = pause + track.count;
            if(this->sector == total)
            {
                this->index++;
                this->sector = 0;
                this->layout.reset();
                continue;
            }
            const bool isPause = this->sector < pause;
            const quint64 count = std::min(MAX_COUNT, (isPause ? pause : total) - this->sector);
            this->sectors.resize(static_cast<size_t>(count) * NCdSector::SIZE);
            if(track.IsAudio())
            {
                if(!isPause)
                {
                    ReadSong(this->sector - pause);
                }
            }
            else
            {
                ReadData(isPause, track.start + PAUSE + this->sector - pause);
            }
            this->sector += count;
        }
    }

    void ReadData(bool isPause, quint64 frame)
    {
        const NOrigin& origin = this->disc.origins[this->index];
        if(!isPause && !this->layout)
        {
            this->layout = this->disc.layouts[*origin.layout].Open(this->disc.input);
        }
        if(origin.isWhole && !isPause)
        {
            static_cast<void>(this->layout->ReadFully(this->sectors.data(), this->sectors.size()));
            return;
        }
        for(size_t start = 0; start < this->sectors.size(); start += NCdSector::SIZE)
        {
            const std::span<quint8, NCdSector::SIZE> whole = std::span(this->sectors).subspan(start).first<NCdSector::SIZE>();
            if(!isPause)
            {
                static_cast<void>(this->layout->ReadFully(whole.data() + NCdSector::MODE_1_DATA_START, NCdSector::DATA_SIZE));
            }
            NCdSector::Make(whole, frame);
            frame++;
        }
    }

    // The tracks of a long song follow each other, so it is unpacked only once.
    void ReadSong(quint64 inside)
    {
        const NOrigin& origin = this->disc.origins[this->index];
        if(!origin.song)
        {
            return;
        }
        const NSong& song = this->disc.songs[*origin.song];
        const quint64 wanted = (origin.songStart + inside) * NCdSector::SIZE;
        if(this->songIndex != origin.song || this->songPosition != wanted)
        {
            this->song = song.content.sound->open();
            this->song->Skip(wanted);
            this->songIndex = origin.song;
            this->songPosition = wanted;
        }
        static_cast<void>(this->song->ReadFully(this->sectors.data(), this->sectors.size()));
        if(this->isBigEndian)
        {
            for(size_t index = 0; index + 1 < this->sectors.size(); index += 2)
            {
                std::swap(this->sectors[index], this->sectors[index + 1]);
            }
        }
        const auto getShare = [&song](quint64 position)
        {
            const double part = static_cast<double>(position) / static_cast<double>(song.count * NCdSector::SIZE);
            return static_cast<quint64>(part * static_cast<double>(song.item.size));
        };
        const quint64 before = getShare(this->songPosition);
        this->songPosition += this->sectors.size();
        this->disc.input.GetMonitor().Advance(getShare(this->songPosition) - before);
    }

    const NDiscInput& disc;
    size_t index;
    size_t end;
    bool hasPauses;
    bool isBigEndian;
    quint64 sector = 0; // in the track, with the pause
    std::vector<quint8> sectors;
    size_t position = 0;
    NSourcePtr layout;
    NSourcePtr song;
    std::optional<size_t> songIndex;
    quint64 songPosition = 0; // in bytes
};

NDiscInput::NDiscInput(const NPackJob& job, const NPackInput& input, bool isDreamcast)
    : input(input)
    , maxEnd(isDreamcast ? DREAMCAST_END : DISC_END)
    , title(job.values.value(TITLE).trimmed())
    , artist(job.values.value(ARTIST).trimmed())
{
    const NPackItem* const system = job.FindFile(SYSTEM);
    const QByteArray systemData = system ? input.Read(*system, NIsoWriter::SYSTEM_SIZE) : QByteArray();
    if(isDreamcast)
    {
        AddDreamcast(job, systemData);
        return;
    }
    QList<NPackItem> files;
    std::ranges::copy_if(job.items, std::back_inserter(files), [](const NPackItem& item)
                         {
                             return item.slot == NPackSlot::MAIN;
                         });
    const NPackItem* const image = job.FindFile(IMAGE);
    const bool isImage = files.size() == 1 && files.front().path.endsWith(QLatin1StringView(".iso"), Qt::CaseInsensitive);
    if(image && !files.isEmpty())
    {
        ThrowUnsupported(image->path); // There is only one track with data.
    }
    if(image || isImage)
    {
        AddImage(image ? *image : files.front());
    }
    else if(!files.isEmpty())
    {
        AddFiles(files, systemData, 0);
    }
    for(const NPackItem& item : job.GetFiles(SONGS))
    {
        AddSong(item);
    }
    if(this->tracks.empty())
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, SONGS);
    }
}

QList<NPackSlot> NDiscInput::GetSlots(bool isDreamcast)
{
    const QStringList sounds = NSoundInput::GetPatterns();
    QList<NPackSlot> places;
    if(isDreamcast)
    {
        QStringList names;
        for(const QString& sound : sounds)
        {
            names << QStringLiteral("track-02") + sound.mid(1) << QStringLiteral("02 ") + sound;
        }
        places.push_back({ WARNING, NSlotKind::ONE_FILE, names, false, {}, {} });
    }
    else
    {
        places.push_back({ IMAGE, NSlotKind::ONE_FILE, { QStringLiteral("track-01.bin") }, false, {}, {} });
    }
    places.push_back({ SYSTEM, NSlotKind::ONE_FILE, { QStringLiteral("IP.BIN") }, false, {}, {} });
    places.push_back({ SONGS, NSlotKind::FILES, sounds, false, {}, {} });
    places.push_back({ NPackSlot::MAIN, NSlotKind::FILES, {}, isDreamcast, {}, {} });
    if(!isDreamcast)
    {
        places.push_back({ TITLE, NSlotKind::ONE_TEXT, {}, false, {}, {} });
        places.push_back({ ARTIST, NSlotKind::ONE_TEXT, {}, false, {}, {} });
    }
    return places;
}

const std::vector<NDiscInput::NTrack>& NDiscInput::GetTracks() const
{
    return this->tracks;
}

quint64 NDiscInput::GetEnd() const
{
    return this->tracks.back().start + this->tracks.back().count;
}

QString NDiscInput::GetTitle() const
{
    return this->title;
}

QString NDiscInput::GetArtist() const
{
    return this->artist;
}

bool NDiscInput::HasTexts() const
{
    const bool hasNames = std::ranges::any_of(this->tracks, [](const NTrack& track)
                                              {
                                                  return !track.title.isEmpty() || !track.artist.isEmpty();
                                              });
    return hasNames || !this->title.isEmpty() || !this->artist.isEmpty();
}

quint8 NDiscInput::GetKind() const
{
    constexpr quint8 WITH_MODE_2 = 0x20;
    const bool hasMode2 = std::ranges::any_of(this->tracks, [](const NTrack& track)
                                              {
                                                  return track.mode == 2;
                                              });
    return hasMode2 ? WITH_MODE_2 : 0;
}

NSourcePtr NDiscInput::Open(bool isBigEndian) const
{
    NSourcePtr source = std::make_unique<NSource>(*this, 0, this->tracks.size(), true, isBigEndian);
    return source;
}

NSourcePtr NDiscInput::OpenTrack(size_t index, bool isBigEndian) const
{
    NSourcePtr source = std::make_unique<NSource>(*this, index, index + 1, false, isBigEndian);
    return source;
}

std::vector<NDiscInput::NPoint> NDiscInput::GetContents() const
{
    constexpr quint8 FIRST = 0xA0;
    constexpr quint8 LAST = 0xA1;
    constexpr quint8 END = 0xA2;
    const NTrack& first = this->tracks.front();
    const NTrack& last = this->tracks.back();
    std::vector<NPoint> points{
        { FIRST, first.IsAudio(), { static_cast<quint8>(first.number), GetKind(), 0 } },
        { LAST, last.IsAudio(), { static_cast<quint8>(last.number), 0, 0 } },
        { END, last.IsAudio(), GetTime(GetEnd()) }
    };
    for(const NTrack& track : this->tracks)
    {
        points.push_back({ static_cast<quint8>(track.number), track.IsAudio(), GetTime(track.start) });
    }
    return points;
}

QByteArray NDiscInput::MakeTexts() const
{
    std::vector<NCdText::NText> texts{ { this->title, this->artist } };
    for(const NTrack& track : this->tracks)
    {
        texts.push_back({ track.title, track.artist });
    }
    const QByteArray packs = NCdText::Make(texts);
    return packs;
}

std::vector<quint8> NDiscInput::MakeFirstPause() const
{
    std::vector<quint8> sectors(PAUSE * NCdSector::SIZE);
    for(quint64 frame = 0; frame < PAUSE && this->tracks.front().mode == 1; frame++)
    {
        NCdSector::Make(std::span(sectors).subspan(static_cast<size_t>(frame) * NCdSector::SIZE).first<NCdSector::SIZE>(), frame);
    }
    return sectors;
}

std::array<quint8, 3> NDiscInput::GetTime(quint64 sector)
{
    constexpr quint64 FRAMES_IN_SECOND = 75;
    constexpr quint64 FRAMES_IN_MINUTE = 60 * FRAMES_IN_SECOND;
    const quint64 frame = sector + PAUSE;
    return { static_cast<quint8>(frame / FRAMES_IN_MINUTE), static_cast<quint8>(frame % FRAMES_IN_MINUTE / FRAMES_IN_SECOND), static_cast<quint8>(frame % FRAMES_IN_SECOND) };
}

void NDiscInput::Copy(NByteSource& source, NByteSink& sink)
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    for(size_t count = source.ReadFully(buffer.data(), buffer.size()); count > 0; count = source.ReadFully(buffer.data(), buffer.size()))
    {
        sink.Write(buffer.data(), count);
    }
}

void NDiscInput::AddTrack(NTrack track, const NOrigin& origin)
{
    track.number = static_cast<int>(this->tracks.size()) + 1;
    if(this->tracks.size() >= MAX_TRACKS || track.start + track.count > this->maxEnd)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->tracks.push_back(std::move(track));
    this->origins.push_back(origin);
}

void NDiscInput::AddFiles(const QList<NPackItem>& items, const QByteArray& system, quint64 start)
{
    AddData(NIsoWriter::MakeLayout(items, static_cast<quint32>(start), system), start, false, 1);
}

// Takes whole sectors as they are.
void NDiscInput::AddImage(const NPackItem& item)
{
    NPackLayout layout;
    layout.AddFile(item);
    std::array<quint8, NCdSector::MODE_START + 1> head{};
    const size_t headSize = this->input.Open(item)->ReadFully(head.data(), head.size());
    const bool isWhole = headSize == head.size() && item.size % NCdSector::SIZE == 0 && std::ranges::equal(NCdSector::SYNC, std::span(head).first<NCdSector::SYNC.size()>());
    AddData(std::move(layout), 0, isWhole, isWhole ? std::clamp<quint8>(head[NCdSector::MODE_START], 1, 2) : 1);
}

void NDiscInput::AddData(NPackLayout layout, quint64 start, bool isWhole, quint8 mode)
{
    const quint64 unit = isWhole ? NCdSector::SIZE : NCdSector::DATA_SIZE;
    NTrack track;
    track.mode = mode;
    track.start = start;
    track.count = (layout.GetSize() + unit - 1) / unit;
    track.count = isWhole ? track.count : std::max(track.count, MIN_TRACK_COUNT);
    this->layouts.push_back(std::move(layout));
    AddTrack(std::move(track), { this->layouts.size() - 1, isWhole, std::nullopt, 0 });
}

void NDiscInput::AddSong(const NPackItem& item)
{
    NSong song{ item, NSoundInput::OpenFile(item), 0 };
    constexpr NSoundFormat DISC;
    const std::optional<NSound>& sound = song.content.sound;
    const bool isRight = sound && sound->format.rate == DISC.rate && sound->format.channels == DISC.channels && sound->format.bits == DISC.bits && !sound->format.isFloat;
    if(!isRight)
    {
        ThrowUnsupported(item.path + QStringLiteral(" (44.1 kHz, 16 bit, 2 channels)"));
    }
    const quint64 samples = sound->count ? *sound->count : NSoundInput::CountSamples(*sound);
    song.count = (samples + SAMPLES_IN_SECTOR - 1) / SAMPLES_IN_SECTOR;
    if(song.count == 0)
    {
        ThrowUnsupported(item.path);
    }
    std::vector<NSoundTrack> parts = song.content.tracks;
    const bool isAlbum = parts.size() > 1;
    if(!isAlbum)
    {
        const QString name = song.content.tags.Get(QStringLiteral("TITLE"));
        parts = { { 1, name.isEmpty() ? NSoundInput::GetTitle(item.path) : name, 0 } };
    }
    const QString person = song.content.tags.Get(QStringLiteral("ARTIST"));
    this->title = this->title.isEmpty() ? song.content.tags.Get(QStringLiteral("ALBUM")) : this->title;
    this->artist = this->artist.isEmpty() ? person : this->artist;
    parts.front().start = 0;
    for(size_t index = 0; index < parts.size(); index++)
    {
        const quint64 first = parts[index].start / SAMPLES_IN_SECTOR;
        const quint64 last = index + 1 < parts.size() ? parts[index + 1].start / SAMPLES_IN_SECTOR : song.count;
        if(first >= last || last > song.count)
        {
            continue;
        }
        // Sound does not follow data without a pause.
        const bool isAfterData = !this->tracks.empty() && !this->tracks.back().IsAudio();
        NTrack track;
        track.pause = isAfterData ? PAUSE : 0;
        track.start = (this->tracks.empty() ? 0 : GetEnd()) + track.pause;
        track.count = last - first;
        track.title = parts[index].title;
        track.artist = person;
        AddTrack(std::move(track), { std::nullopt, false, this->songs.size(), first });
    }
    this->songs.push_back(std::move(song));
}

void NDiscInput::AddDreamcast(const NPackJob& job, const QByteArray& system)
{
    QList<NPackItem> files;
    std::ranges::copy_if(job.items, std::back_inserter(files), [](const NPackItem& item)
                         {
                             return item.slot == NPackSlot::MAIN;
                         });
    // An unpacked disc has a folder for each part.
    const QString lowFolder = FindFolder(files, 1);
    const QString highFolder = FindFolder(files, 3);
    const bool hasFolders = !highFolder.isEmpty();
    const QList<NPackItem> lowFiles = hasFolders && !lowFolder.isEmpty() ? TakeFolder(files, lowFolder) : QList<NPackItem>();
    files = hasFolders ? TakeFolder(files, highFolder) : files;
    AddFiles(lowFiles, {}, 0);
    QList<NPackItem> music = job.GetFiles(SONGS);
    const NPackItem* const warning = job.FindFile(WARNING);
    static const QRegularExpression SECOND(QStringLiteral("(?:^|/)(?:track-02\\.|02 )[^/]*$"));
    if(warning)
    {
        AddSong(*warning);
    }
    else if(!music.isEmpty() && SECOND.match(music.constFirst().path).hasMatch())
    {
        AddSong(music.takeFirst());
    }
    else
    {
        NTrack silence;
        silence.pause = PAUSE;
        silence.start = GetEnd() + PAUSE;
        silence.count = MIN_TRACK_COUNT;
        AddTrack(silence, {});
    }
    if(this->tracks.size() != 2 || GetEnd() + PAUSE > NDiscTracks::HIGH_DENSITY_START)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    AddFiles(files, system, NDiscTracks::HIGH_DENSITY_START);
    for(const NPackItem& item : music)
    {
        AddSong(item);
    }
}

}
