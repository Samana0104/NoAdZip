#include "NSacdFormat.h"

#include <QFileInfo>

#include "NByteParser.h"
#include "NDsdFile.h"
#include "NNameDecoder.h"
#include "NSoundTags.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 2048;
constexpr quint64 WHOLE_SECTOR_SIZE = 2064; // some images keep what surrounds the data
constexpr quint64 WHOLE_HEAD_SIZE = 12;
constexpr quint64 MASTER_SECTOR = 510;
constexpr quint64 MAX_TRACKS = 255;
constexpr quint32 DSD_RATE = 64 * 44100;

// The place of the data in the sectors of an image
struct NSectors
{
    quint64 step = SECTOR_SIZE;
    quint64 start = 0;
};

[[nodiscard]] std::optional<NSectors> FindSectors(const NFileReader& file)
{
    std::optional<NSectors> found;
    for(const NSectors& sectors : { NSectors{}, NSectors{ WHOLE_SECTOR_SIZE, WHOLE_HEAD_SIZE } })
    {
        if(!found && file.Peek(MASTER_SECTOR * sectors.step + sectors.start, 8) == "SACDMTOC")
        {
            found = sectors;
        }
    }
    return found;
}

[[nodiscard]] QByteArray ReadSector(const NFileReader& file, const NSectors& sectors, quint64 number)
{
    const QByteArray data = file.ReadBlock(number * sectors.step + sectors.start, SECTOR_SIZE);
    return data;
}

// Times count frames, of which 75 are in a second.
[[nodiscard]] quint32 ReadTime(NByteParser& parser)
{
    constexpr quint32 SECONDS = 60;
    const quint32 minutes = parser.ReadU8();
    const quint32 seconds = parser.ReadU8();
    const quint32 frames = parser.ReadU8();
    return (minutes * SECONDS + seconds) * NDsdSound::FRAMES_IN_SECOND + frames;
}

struct NSacdTrack
{
    quint64 sector = 0;
    quint32 start = 0; // frame
    quint32 count = 0; // of frames
    QString title;
    QString artist;
};

// The disc can hold everything twice: for two channels, and for more.
struct NSacdArea
{
    unsigned channels = 0;
    bool isPacked = false;
    quint64 endSector = 0;
    std::vector<NSacdTrack> tracks;
};

// Joins the pieces of the frames of one track, which are spread over the sectors.
class NFrameReader final
{
public:
    NFrameReader(NFileReaderPtr file, const NSectors& sectors, const NSacdArea& area, const NSacdTrack& track, quint64 skipped)
        : file(std::move(file))
        , sectors(sectors)
        , sector(track.sector)
        , endSector(area.endSector)
        , firstFrame(track.start + skipped)
        , left(track.count - std::min<quint64>(skipped, track.count))
    {
    }

    // Returns nothing at the end.
    [[nodiscard]] QByteArray Read()
    {
        while(this->frames.empty() && this->left > 0 && this->sector <= this->endSector)
        {
            ReadNext();
            if(this->sector > this->endSector)
            {
                Finish();
            }
        }
        QByteArray frame;
        if(!this->frames.empty() && this->left > 0)
        {
            frame = this->frames.front();
            this->frames.pop_front();
            this->left--;
        }
        return frame;
    }

private:
    void ReadNext()
    {
        constexpr quint8 PACKED_FLAG = 1;
        constexpr quint64 CHANNEL_SIZE = 1; // packed frames also say which channels they have
        constexpr quint16 START_FLAG = 0x8000;
        constexpr quint16 SIZE_MASK = 0x07FF;
        constexpr unsigned KIND_SHIFT = 11;
        constexpr quint16 SOUND = 2;
        constexpr qsizetype MAX_FRAME_SIZE = 1024 * 1024;
        NByteParser parser(ReadSector(*this->file, this->sectors, this->sector));
        this->sector++;
        const quint8 head = parser.ReadU8();
        const int packetCount = head >> 5;
        const int frameCount = head >> 2 & 0x07;
        std::vector<quint16> packets;
        for(int index = 0; index < packetCount; index++)
        {
            packets.push_back(parser.ReadBe16());
        }
        std::vector<quint32> times;
        for(int index = 0; index < frameCount; index++)
        {
            times.push_back(ReadTime(parser));
            parser.Skip((head & PACKED_FLAG) != 0 ? CHANNEL_SIZE : 0);
        }
        size_t started = 0;
        for(const quint16 packet : packets)
        {
            const QByteArray data = parser.ReadBytes(std::min<quint64>(packet & SIZE_MASK, parser.GetLeft()));
            if((packet >> KIND_SHIFT & 0x07) != SOUND)
            {
                continue;
            }
            if((packet & START_FLAG) != 0)
            {
                Finish();
                this->isInFrame = started < times.size() && times[started] >= this->firstFrame;
                started++;
            }
            if(this->isInFrame)
            {
                this->current += data;
                if(this->current.size() > MAX_FRAME_SIZE)
                {
                    ThrowDamaged();
                }
            }
        }
    }

    void Finish()
    {
        if(!this->current.isEmpty())
        {
            this->frames.push_back(std::exchange(this->current, {}));
        }
        this->isInFrame = false;
    }

    NFileReaderPtr file;
    NSectors sectors;
    quint64 sector;
    quint64 endSector;
    quint64 firstFrame;
    quint64 left; // frames
    std::deque<QByteArray> frames;
    QByteArray current;
    bool isInFrame = false;
};

// Frames that are not packed, one after another
class NPlainFrames final : public NByteSource
{
public:
    NPlainFrames(NFrameReader reader, size_t frameSize)
        : reader(std::move(reader))
        , frameSize(frameSize)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == static_cast<size_t>(this->frame.size()))
        {
            this->frame = this->reader.Read();
            this->position = 0;
            if(!this->frame.isEmpty() && static_cast<size_t>(this->frame.size()) != this->frameSize)
            {
                ThrowDamaged();
            }
        }
        const size_t count = std::min(size, static_cast<size_t>(this->frame.size()) - this->position);
        std::copy_n(this->frame.constData() + this->position, count, out);
        this->position += count;
        return count;
    }

private:
    NFrameReader reader;
    size_t frameSize;
    QByteArray frame;
    size_t position = 0;
};

[[nodiscard]] QString DecodeText(const QByteArray& text, quint8 letters)
{
    static constexpr std::array<unsigned, 8> CODE_PAGES{ 0, NNameDecoder::WESTERN, NNameDecoder::WESTERN, NNameDecoder::JAPANESE, NNameDecoder::KOREAN, NNameDecoder::CHINESE, NNameDecoder::TRADITIONAL_CHINESE, NNameDecoder::WESTERN };
    const unsigned codePage = letters < CODE_PAGES.size() ? CODE_PAGES[letters] : 0;
    const std::optional<QString> converted = codePage == 0 ? std::nullopt : NNameDecoder::Convert(text, codePage);
    const QString decoded = converted ? *converted : NNameDecoder::Decode(text);
    return decoded.simplified();
}

void ReadTexts(const QByteArray& data, quint8 letters, std::vector<NSacdTrack>& tracks)
{
    constexpr quint64 HEAD_SIZE = 8;
    constexpr quint64 COUNT_SIZE = 4;
    constexpr quint8 TITLE = 1;
    constexpr quint8 ARTIST = 2;
    for(size_t index = 0; index < tracks.size(); index++)
    {
        NByteParser offsets(data);
        offsets.Seek(HEAD_SIZE + index * sizeof(quint16));
        const quint16 offset = offsets.ReadBe16();
        if(offset == 0 || offset + COUNT_SIZE > static_cast<quint64>(data.size()))
        {
            continue;
        }
        NByteParser parser(data);
        parser.Seek(offset);
        const quint8 count = parser.ReadU8();
        parser.Skip(COUNT_SIZE - 1);
        for(quint8 item = 0; item < count && parser.GetLeft() > 2; item++)
        {
            const quint8 kind = parser.ReadU8();
            parser.Skip(1);
            const qsizetype start = static_cast<qsizetype>(parser.GetPos());
            const qsizetype end = data.indexOf('\0', start);
            const QByteArray text = data.mid(start, end < 0 ? -1 : end - start);
            QString& target = kind == ARTIST ? tracks[index].artist : tracks[index].title;
            target = kind == TITLE || kind == ARTIST ? DecodeText(text, letters) : target;
            // Zeros fill the space up to the next text.
            qsizetype next = start + text.size();
            while(next < data.size() && data.at(next) == '\0')
            {
                next++;
            }
            parser.Seek(static_cast<quint64>(next));
        }
    }
}

[[nodiscard]] NSacdArea ReadArea(const NFileReader& file, const NSectors& sectors, quint64 sector)
{
    constexpr quint64 SIZE_OFFSET = 10;
    constexpr quint64 SPEED_OFFSET = 20;
    constexpr quint64 CHANNELS_OFFSET = 32;
    constexpr quint64 COUNT_OFFSET = 69;
    constexpr quint64 LETTERS_OFFSET = 90; // of the first language
    constexpr quint64 HEAD_SIZE = 8;
    constexpr quint8 NORMAL_SPEED = 4;
    constexpr quint8 PACKING_MASK = 0x0F;
    constexpr quint16 MAX_SIZE = 256; // sectors
    NByteParser head(ReadSector(file, sectors, sector));
    const QByteArray name = head.ReadBytes(HEAD_SIZE);
    NSacdArea area;
    if(name != "TWOCHTOC" && name != "MULCHTOC")
    {
        return area;
    }
    head.Seek(SIZE_OFFSET);
    const quint16 size = std::min(head.ReadBe16(), MAX_SIZE);
    head.Seek(SPEED_OFFSET);
    const quint8 speed = head.ReadU8();
    area.isPacked = (head.ReadU8() & PACKING_MASK) == 0;
    head.Seek(CHANNELS_OFFSET);
    area.channels = head.ReadU8();
    head.Seek(COUNT_OFFSET);
    area.tracks.resize(head.ReadU8());
    head.Skip(2 + sizeof(quint32)); // the first sector of the sound
    area.endSector = head.ReadBe32();
    head.Seek(LETTERS_OFFSET);
    const quint8 letters = head.ReadU8();
    if(speed != NORMAL_SPEED || area.channels == 0 || area.channels > NDsdFile::MAX_CHANNELS)
    {
        ThrowUnsupported(QStringLiteral("SACD"));
    }
    area.endSector = std::min(area.endSector, file.GetSize() / sectors.step - 1);
    for(quint16 index = 1; index < size; index++)
    {
        const QByteArray data = ReadSector(file, sectors, sector + index);
        NByteParser parser(data);
        const QByteArray part = parser.ReadBytes(HEAD_SIZE);
        if(part == "SACDTRL1")
        {
            for(NSacdTrack& track : area.tracks)
            {
                track.sector = parser.ReadBe32();
            }
        }
        else if(part == "SACDTRL2")
        {
            for(NSacdTrack& track : area.tracks)
            {
                track.start = ReadTime(parser);
                parser.Skip(1);
            }
            parser.Seek(HEAD_SIZE + MAX_TRACKS * sizeof(quint32));
            for(NSacdTrack& track : area.tracks)
            {
                track.count = ReadTime(parser);
                parser.Skip(1);
            }
        }
        else if(part == "SACDTTxt")
        {
            QByteArray texts = data; // they can go on in the next sectors, which have no name
            for(quint16 next = index + 1; next < size; next++)
            {
                const QByteArray more = ReadSector(file, sectors, sector + next);
                if(more.startsWith("SACD"))
                {
                    break;
                }
                texts += more;
            }
            ReadTexts(texts, letters, area.tracks);
        }
    }
    return area;
}

void ReadAlbum(const NFileReader& file, const NSectors& sectors, NSoundTags& tags)
{
    constexpr quint64 LETTERS_OFFSET = 138; // of the first language
    constexpr quint64 DATE_OFFSET = 120;
    constexpr quint64 TEXT_OFFSET = 16;
    NByteParser head(ReadSector(file, sectors, MASTER_SECTOR));
    head.Seek(DATE_OFFSET);
    const quint16 year = head.ReadBe16();
    head.Seek(LETTERS_OFFSET);
    const quint8 letters = head.ReadU8();
    const QByteArray data = ReadSector(file, sectors, MASTER_SECTOR + 1);
    if(data.startsWith("SACDText"))
    {
        NByteParser parser(data);
        parser.Seek(TEXT_OFFSET);
        for(const QString& name : { QStringLiteral("ALBUM"), QStringLiteral("ALBUMARTIST"), QStringLiteral("ORGANIZATION"), QStringLiteral("COPYRIGHT") })
        {
            const quint16 offset = parser.ReadBe16();
            if(offset != 0 && offset < data.size())
            {
                tags.Add(name, DecodeText(data.mid(offset, qstrnlen(data.constData() + offset, data.size() - offset)), letters));
            }
        }
    }
    tags.Add(QStringLiteral("DATE"), year == 0 ? QString() : QString::number(year));
}

}

QStringList NSacdFormat::GetSuffixes() const
{
    return { QStringLiteral("iso") };
}

bool NSacdFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindSectors(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NSacdFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 AREAS_OFFSET = 64;
    const NSectors sectors = FindSectors(*file).value_or(NSectors{});
    NByteParser master(ReadSector(*file, sectors, MASTER_SECTOR));
    master.Seek(AREAS_OFFSET);
    std::vector<std::pair<QString, NSacdArea>> areas;
    for(const QString& folder : { QStringLiteral("Stereo"), QStringLiteral("Multichannel") })
    {
        const quint32 sector = master.ReadBe32();
        static_cast<void>(master.ReadBe32()); // a copy
        NSacdArea area = sector == 0 ? NSacdArea{} : ReadArea(*file, sectors, sector);
        if(!area.tracks.empty())
        {
            areas.push_back({ folder, std::move(area) });
        }
    }
    if(areas.empty())
    {
        ThrowDamaged();
    }
    auto reader = std::make_unique<NPackedReader>();
    NSoundTags tags;
    ReadAlbum(*file, sectors, tags);
    for(const auto& [folder, area] : areas)
    {
        const QString prefix = areas.size() > 1 ? folder + QLatin1Char('/') : QString();
        for(size_t index = 0; index < area.tracks.size(); index++)
        {
            const NSacdTrack& track = area.tracks[index];
            NDsdSound sound;
            sound.rate = DSD_RATE;
            sound.channels = area.channels;
            const size_t frameCount = sound.GetFrameCount();
            const NDsdSound settings = sound;
            sound.count = quint64{ track.count } * frameCount;
            NSacdArea place;
            place.isPacked = area.isPacked;
            place.endSector = area.endSector;
            sound.open = [file, sectors, place, track, settings, frameCount](quint64 start)
            {
                NFrameReader frames(file, sectors, place, track, start / frameCount);
                NSourcePtr source;
                if(place.isPacked)
                {
                    source = NDsdFile::OpenDst(settings, [frames]() mutable
                                               {
                                                   const QByteArray frame = frames.Read();
                                                   return frame;
                                               });
                }
                else
                {
                    source = std::make_unique<NPlainFrames>(std::move(frames), frameCount * settings.channels);
                }
                source->Skip(start % frameCount * settings.channels);
                return source;
            };
            NDsdFile::Add(*reader, prefix + NSoundFiles::GetTrackName(static_cast<int>(index) + 1, track.title), sound);
            tags.Add(QStringLiteral("ARTIST"), track.artist);
        }
    }
    tags.AddFiles(*reader, file, QFileInfo(file->GetPath()).completeBaseName());
    return reader;
}

}
