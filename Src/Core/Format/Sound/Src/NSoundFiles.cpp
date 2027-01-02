#include "NSoundFiles.h"

#include "NArchiveError.h"
#include "NBlockSource.h"
#include "NByteBuilder.h"
#include "NCueSheet.h"
#include "NProgramFile.h"
#include "NSoundSpeakers.h"

namespace NoAdZip
{

namespace
{

// Puts texts between the parts of a stream, such as the head of a WAV file in front of each track.
class NFramedSource final : public NByteSource
{
public:
    struct NPart
    {
        QByteArray text;
        std::optional<quint64> size; // of the piece of the stream that follows, or nullopt for all of it
    };

    NFramedSource(NSourcePtr source, std::vector<NPart> parts)
        : source(std::move(source))
        , parts(std::move(parts))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && this->index < this->parts.size())
        {
            const NPart& part = this->parts[this->index];
            const quint64 textSize = static_cast<quint64>(part.text.size());
            if(this->position < textSize)
            {
                count = std::min(size, static_cast<size_t>(textSize - this->position));
                std::memcpy(out, part.text.constData() + this->position, count);
            }
            else
            {
                const quint64 left = part.size ? textSize + *part.size - this->position : size;
                count = left == 0 ? 0 : this->source->Read(out, static_cast<size_t>(std::min<quint64>(size, left)));
                if(count == 0 && part.size && left > 0)
                {
                    ThrowDamaged();
                }
            }
            this->position += count;
            if(count == 0)
            {
                this->index++;
                this->position = 0;
            }
        }
        return count;
    }

private:
    NSourcePtr source;
    std::vector<NPart> parts;
    size_t index = 0;
    quint64 position = 0; // in the text and the piece of the current part
};

}

QByteArray NSoundFiles::MakeWavHead(const NSoundFormat& format, quint64 size, bool isOld)
{
    constexpr quint16 WHOLE_NUMBERS = 1;
    constexpr quint16 FLOATS = 3;
    constexpr quint16 LONG_FORMAT = 0xFFFE; // for sound that old programs would misunderstand
    constexpr quint32 SHORT_SIZE = 16;
    constexpr quint32 LONG_SIZE = 40;
    constexpr quint16 EXTRA_SIZE = 22;
    constexpr unsigned MAX_OLD_BITS = 16;
    constexpr quint32 LARGE = 0xFFFFFFFF; // the real size is in another place
    constexpr quint32 LARGE_SIZE = 28;
    constexpr quint32 CHUNK_HEAD_SIZE = 8;
    const unsigned storedBits = format.GetSampleSize() * 8;
    const quint16 kind = format.isFloat ? FLOATS : WHOLE_NUMBERS;
    const bool isLong = !isOld && (format.channels > 2 || (!format.isFloat && format.bits > MAX_OLD_BITS) || storedBits != format.bits);
    const quint32 formatSize = isLong ? LONG_SIZE : SHORT_SIZE;
    const quint64 padding = size % 2;
    const quint64 restSize = 4 + CHUNK_HEAD_SIZE + formatSize + CHUNK_HEAD_SIZE + size + padding;
    const bool isLarge = restSize + CHUNK_HEAD_SIZE + LARGE_SIZE >= LARGE;
    NByteBuilder head;
    head.AddBytes(isLarge ? QByteArrayLiteral("RF64") : QByteArrayLiteral("RIFF"));
    head.AddLe(isLarge ? LARGE : static_cast<quint32>(restSize));
    head.AddBytes(QByteArrayLiteral("WAVE"));
    if(isLarge)
    {
        head.AddBytes(QByteArrayLiteral("ds64"));
        head.AddLe(LARGE_SIZE);
        head.AddLe(restSize + CHUNK_HEAD_SIZE + LARGE_SIZE);
        head.AddLe(size);
        head.AddLe(size / format.GetFrameSize());
        head.AddLe(quint32{ 0 });
    }
    head.AddBytes(QByteArrayLiteral("fmt "));
    head.AddLe(formatSize);
    head.AddLe(isLong ? LONG_FORMAT : kind);
    head.AddLe(static_cast<quint16>(format.channels));
    head.AddLe(format.rate);
    head.AddLe(format.rate * format.GetFrameSize());
    head.AddLe(static_cast<quint16>(format.GetFrameSize()));
    head.AddLe(static_cast<quint16>(storedBits));
    if(isLong)
    {
        head.AddLe(EXTRA_SIZE);
        head.AddLe(static_cast<quint16>(format.bits));
        head.AddLe(NSoundSpeakers::Get(format));
        head.AddLe(kind);
        head.AddBytes(QByteArray::fromHex("000000001000800000aa00389b71"));
    }
    head.AddBytes(QByteArrayLiteral("data"));
    head.AddLe(isLarge ? LARGE : static_cast<quint32>(size));
    return QByteArray(reinterpret_cast<const char*>(head.GetBytes().data()), static_cast<qsizetype>(head.GetBytes().size()));
}

QByteArray NSoundFiles::MakeWav(const NSound& sound)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    const quint64 size = sound.count.value_or(0) * sound.format.GetFrameSize();
    if(size > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray made = MakeWavHead(sound.format, size);
    const qsizetype headSize = made.size();
    made.resize(headSize + static_cast<qsizetype>(size));
    const NSourcePtr source = sound.open();
    source->ReadExact(reinterpret_cast<quint8*>(made.data()) + headSize, static_cast<size_t>(size));
    return made;
}

QString NSoundFiles::GetTrackName(int number, const QString& title)
{
    const QString digits = QStringLiteral("%1").arg(number, 2, 10, QLatin1Char('0'));
    const QString clean = NProgramFile::CleanName(title).simplified();
    const QString name = clean.isEmpty() ? QStringLiteral("track-") + digits : digits + QLatin1Char(' ') + clean;
    return name;
}

void NSoundFiles::Add(NPackedReader& reader, const QString& name, const NSound& sound, const std::vector<NSoundTrack>& tracks)
{
    const quint64 frameSize = sound.format.GetFrameSize();
    if(frameSize == 0 || sound.count.value_or(0) > std::numeric_limits<qint64>::max() / 2 / frameSize)
    {
        ThrowDamaged();
    }
    struct NFile
    {
        QString name;
        std::optional<quint64> size;
    };
    std::vector<NFramedSource::NPart> parts;
    std::vector<NFile> files;
    const auto addFile = [&parts, &files, &sound, frameSize](const QString& path, quint64 start, quint64 end)
    {
        const quint64 size = (end - start) * frameSize;
        const QByteArray head = MakeWavHead(sound.format, size);
        const quint64 padding = size % 2;
        parts.push_back({ head, size });
        parts.push_back({ QByteArray(static_cast<qsizetype>(padding), '\0'), 0 });
        files.push_back({ path, static_cast<quint64>(head.size()) + size + padding });
    };
    std::vector<NSoundTrack> used;
    for(const NSoundTrack& track : tracks)
    {
        if(track.start < sound.count.value_or(0) && (used.empty() || track.start > used.back().start))
        {
            used.push_back(track);
        }
    }
    if(!sound.count)
    {
        // The size comes at the start of the file, so it says that the sound goes on until the end.
        constexpr quint64 MAX_WAV_SIZE = 0xFFFFFFFF - 128;
        parts.push_back({ sound.head.isEmpty() ? MakeWavHead(sound.format, MAX_WAV_SIZE / frameSize * frameSize) : sound.head, std::nullopt });
        files.push_back({ name, std::nullopt });
    }
    else if(used.size() > 1)
    {
        // Some albums hide a song in front of the first one. A short silence there is not interesting.
        constexpr quint64 HIDDEN_SECONDS = 5;
        if(used.front().start > HIDDEN_SECONDS * sound.format.rate)
        {
            addFile(GetTrackName(0, {}), 0, used.front().start);
        }
        else
        {
            used.front().start = 0;
        }
        for(size_t index = 0; index < used.size(); index++)
        {
            addFile(GetTrackName(used[index].number, used[index].title), used[index].start, index + 1 < used.size() ? used[index + 1].start : *sound.count);
        }
    }
    else if(!sound.head.isEmpty())
    {
        const quint64 size = *sound.count * frameSize;
        parts.push_back({ sound.head, size });
        parts.push_back({ sound.tail, sound.hasRest ? std::nullopt : std::optional(quint64{ 0 }) });
        files.push_back({ name, sound.hasRest ? std::nullopt : std::optional(static_cast<quint64>(sound.head.size() + sound.tail.size()) + size) });
    }
    else
    {
        addFile(name, 0, *sound.count);
    }

    reader.AddStream([parts, open = sound.open]
                     {
                         NSourcePtr source = std::make_unique<NFramedSource>(open(), parts);
                         return source;
                     },
                     sound.memory);
    quint64 offset = 0;
    for(const NFile& file : files)
    {
        NArchiveEntry entry;
        entry.path = file.name + QStringLiteral(".wav");
        entry.size = file.size ? static_cast<qint64>(*file.size) : NArchiveEntry::UNKNOWN_SIZE;
        reader.AddFile(std::move(entry), NPackedFile{ offset, file.size, {}, {}, {} });
        offset += file.size.value_or(0);
    }
}

NSourcePtr NSoundFiles::OpenBlocks(const NSoundFormat& format, std::vector<quint32> counts, NUnpack unpack)
{
    // Small blocks would keep the threads busy with waiting for each other.
    constexpr quint64 MIN_COUNT = 32 * 1024;
    struct NGroup
    {
        size_t first = 0;
        size_t end = 0;
        quint64 count = 0; // of samples
    };
    std::vector<NGroup> groups;
    for(size_t index = 0; index < counts.size(); index++)
    {
        if(groups.empty() || groups.back().count >= MIN_COUNT)
        {
            groups.push_back({ index, index, 0 });
        }
        groups.back().end = index + 1;
        groups.back().count += counts[index];
    }
    const quint64 maxCount = groups.empty() ? 0 : std::ranges::max_element(groups, {}, &NGroup::count)->count;
    const quint64 groupCount = groups.size();
    NSourcePtr source = std::make_unique<NBlockSource>(groupCount, maxCount * format.GetFrameSize(), [format, groups = std::move(groups), counts = std::move(counts), unpack = std::move(unpack)](quint64 number)
                                                       {
                                                           const NGroup& group = groups[number];
                                                           NSampleSource::NSamples samples;
                                                           for(size_t index = group.first; index < group.end; index++)
                                                           {
                                                               const size_t wanted = samples.size() + size_t{ counts[index] } * format.channels;
                                                               unpack(index, samples);
                                                               if(samples.size() < wanted)
                                                               {
                                                                   ThrowDamaged();
                                                               }
                                                               samples.resize(wanted);
                                                           }
                                                           NBlockSource::NBlock data;
                                                           NSampleSource::Store(samples, format, data);
                                                           return data;
                                                       });
    return source;
}

std::vector<NSoundTrack> NSoundFiles::GetTracks(const NCueSheet& sheet, size_t file, quint32 rate)
{
    std::vector<NSoundTrack> tracks;
    for(const NCueSheet::NTrack& track : sheet.tracks)
    {
        const NCueSheet::NIndex* const start = track.GetStart();
        if(start != nullptr && start->file == file)
        {
            tracks.push_back({ track.number, track.title, start->sector * rate / NCueSheet::SECTORS_IN_SECOND });
        }
    }
    return tracks;
}

}
