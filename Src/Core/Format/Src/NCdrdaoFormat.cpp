#include "NCdrdaoFormat.h"

#include <QRegularExpression>

#include "NDiscTracks.h"
#include "NNameDecoder.h"
#include "NTrackFiles.h"
#include "NWaveFormat.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_LIST_SIZE = 1024 * 1024;

[[nodiscard]] QString ReadList(const NFileReader& file)
{
    static const QRegularExpression COMMENT(QStringLiteral("//[^\\n]*"));
    static const QRegularExpression KIND(QStringLiteral("^\\s*(?:CATALOG\\s+\"[^\"]*\"\\s*)?CD_(?:DA|ROM|ROM_XA|I)\\b"));
    static const QRegularExpression TRACK(QStringLiteral("\\bTRACK\\s+(?:AUDIO|MODE)"));
    const quint64 size = file.GetSize();
    QString text = size > static_cast<quint64>(MAX_LIST_SIZE) ? QString() : NNameDecoder::Decode(file.Peek(0, static_cast<size_t>(size)));
    text.remove(COMMENT);
    const bool isList = !text.contains(QChar(u'\0')) && text.contains(KIND) && text.contains(TRACK);
    return isList ? text : QString();
}

class NListParser final
{
public:
    NListParser(NFileReaderPtr file, const QString& text)
        : file(std::move(file))
        , files(this->file)
    {
        static const QRegularExpression WORD(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"|[{}]|[^\\s{}\"]+"));
        for(const QRegularExpressionMatch& match : WORD.globalMatch(text))
        {
            this->words.push_back(match.captured());
        }
    }

    [[nodiscard]] std::vector<NDiscTrack> Parse()
    {
        while(!IsAtEnd())
        {
            const QString word = Take();
            if(word == QLatin1StringView("TRACK"))
            {
                StartTrack();
            }
            else if(word == QLatin1StringView("CD_TEXT"))
            {
                ReadTexts();
            }
            else if(word == QLatin1StringView("FILE") || word == QLatin1StringView("AUDIOFILE") || word == QLatin1StringView("DATAFILE"))
            {
                ReadFile(word == QLatin1StringView("DATAFILE"));
            }
            else if(word == QLatin1StringView("START") && !this->tracks.empty())
            {
                NDiscTrack& track = this->tracks.back();
                // The silence in front of the file is a part of the pause.
                const quint64 pause = TakeTime().value_or(track.count + this->silence);
                track.pauseCount = pause - std::min(pause, this->silence);
            }
            else if((word == QLatin1StringView("SILENCE") || word == QLatin1StringView("ZERO") || word == QLatin1StringView("PREGAP")) && !this->tracks.empty())
            {
                const quint64 count = TakeTime().value_or(0);
                this->missing += count;
                this->silence += count;
            }
        }
        for(NDiscTrack& track : this->tracks)
        {
            track.pauseCount = std::min(track.pauseCount, track.count);
        }
        return std::move(this->tracks);
    }

private:
    [[nodiscard]] bool IsAtEnd() const
    {
        return this->position >= this->words.size();
    }

    [[nodiscard]] QString Take()
    {
        const QString word = this->words.value(this->position);
        this->position++;
        return word;
    }

    [[nodiscard]] QString TakeText()
    {
        QString text = Take();
        text = text.startsWith(QLatin1Char('"')) ? text.sliced(1, text.size() - 2) : text;
        text.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        return text;
    }

    // Sectors. Sound can also be counted in samples.
    [[nodiscard]] std::optional<quint64> TakeTime()
    {
        constexpr quint64 SAMPLES_IN_SECTOR = 588;
        static const QRegularExpression TIME(QStringLiteral("^(\\d{1,4}):(\\d{1,2}):(\\d{1,2})$"));
        static const QRegularExpression COUNT(QStringLiteral("^\\d{1,12}$"));
        const QString word = this->words.value(this->position);
        const QRegularExpressionMatch time = TIME.match(word);
        std::optional<quint64> sectors;
        if(time.hasMatch())
        {
            sectors = (time.captured(1).toULongLong() * 60 + time.captured(2).toULongLong()) * 75 + time.captured(3).toULongLong();
        }
        else if(COUNT.match(word).hasMatch())
        {
            sectors = word.toULongLong() / SAMPLES_IN_SECTOR;
        }
        this->position += sectors ? 1 : 0;
        return sectors;
    }

    void StartTrack()
    {
        constexpr quint32 SUB_SIZE = 96;
        static const QMap<QString, quint32> SIZES{ { QStringLiteral("AUDIO"), 2352 }, { QStringLiteral("MODE1"), 2048 }, { QStringLiteral("MODE1_RAW"), 2352 }, { QStringLiteral("MODE2"), 2336 }, { QStringLiteral("MODE2_RAW"), 2352 }, { QStringLiteral("MODE2_FORM1"), 2048 }, { QStringLiteral("MODE2_FORM_MIX"), 2336 } };
        constexpr size_t MAX_TRACKS = 1000;
        const QString mode = Take();
        if(!SIZES.contains(mode) || this->tracks.size() >= MAX_TRACKS)
        {
            ThrowUnsupported(QStringLiteral("TOC ") + mode);
        }
        NDiscTrack track;
        track.number = static_cast<int>(this->tracks.size()) + 1;
        track.isAudio = mode == QLatin1StringView("AUDIO");
        track.sectorSize = SIZES.value(mode);
        const QString next = this->words.value(this->position);
        const bool hasSub = next == QLatin1StringView("RW") || next == QLatin1StringView("RW_RAW");
        track.step = track.sectorSize + (hasSub ? SUB_SIZE : 0);
        this->tracks.push_back(track);
        this->silence = 0;
    }

    // Takes the title in the first language.
    void ReadTexts()
    {
        int depth = 0;
        do
        {
            const QString word = Take();
            depth += word == QLatin1Char('{') ? 1 : word == QLatin1Char('}') ? -1
                                                                             : 0;
            if(word == QLatin1StringView("TITLE") && !this->tracks.empty())
            {
                const QString title = TakeText();
                this->tracks.back().title = this->tracks.back().title.isEmpty() ? title : this->tracks.back().title;
            }
        } while(depth > 0 && !IsAtEnd());
    }

    void ReadFile(bool isData)
    {
        if(this->tracks.empty())
        {
            ThrowDamaged();
        }
        NDiscTrack& track = this->tracks.back();
        const NExtent whole = this->files.Add(TakeText());
        NExtent data = whole;
        bool isSwapped = false;
        if(this->words.value(this->position) == QLatin1StringView("SWAP"))
        {
            this->position++;
            isSwapped = true;
        }
        if(this->words.value(this->position).startsWith(QLatin1Char('#')))
        {
            Skip(data, Take().mid(1).toULongLong());
        }
        const NFileReader view(this->file, { whole });
        const bool isWav = track.isAudio && view.Peek(0, 4) == "RIFF";
        if(isWav)
        {
            const NExtent samples = NWaveFormat::ReadHead(view).data;
            data = { whole.offset + samples.offset, samples.size };
        }
        std::optional<quint64> count = TakeTime();
        if(!isData)
        {
            // The first number is the start.
            Skip(data, count.value_or(0) * track.step);
            count = TakeTime();
        }
        const quint64 available = data.size / track.step;
        const quint64 used = count.value_or(0) == 0 ? available : std::min(*count, available);
        if(track.count > 0)
        {
            // Another piece of the same track. Only one that follows the first one can be shown.
            if(data.offset != track.offset + track.count * track.step)
            {
                ThrowUnsupported(QStringLiteral("TOC FILE"));
            }
            track.count += used;
            return;
        }
        const size_t index = this->tracks.size() - 1;
        track.start = this->missing + (index == 0 ? 0 : this->tracks[index - 1].start + this->tracks[index - 1].count);
        this->missing = 0;
        track.offset = data.offset;
        track.isBigEndian = track.isAudio && !isWav && !isSwapped;
        track.count = used;
    }

    static void Skip(NExtent& data, quint64 size)
    {
        if(size > data.size)
        {
            ThrowDamaged();
        }
        data.offset += size;
        data.size -= size;
    }

    NFileReaderPtr file;
    NTrackFiles files;
    QStringList words;
    qsizetype position = 0;
    std::vector<NDiscTrack> tracks;
    quint64 missing = 0; // sectors in front of the next file that the image does not have
    quint64 silence = 0; // the ones of the current track
};

}

QStringList NCdrdaoFormat::GetSuffixes() const
{
    return { QStringLiteral("toc") };
}

bool NCdrdaoFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = !ReadList(file).isEmpty();
    return isMatch;
}

NArchiveReaderPtr NCdrdaoFormat::Open(const NFileReaderPtr& file) const
{
    const QString text = ReadList(*file);
    NArchiveReaderPtr reader = NDiscTracks::Open(file, NListParser(file, text).Parse());
    return reader;
}

}
