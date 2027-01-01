#include "NCdWriter.h"

#include <QFileInfo>

#include "NCdSector.h"
#include "NCueSheet.h"
#include "NDiscInput.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView GDI{ "gdi" };
constexpr QLatin1StringView TOC{ "toc" };

[[nodiscard]] QString GetBase(const NFileWriter& out)
{
    const QString base = QFileInfo(out.GetPath()).completeBaseName();
    return base;
}

void WriteCue(const NDiscInput& disc, NFileWriter& out)
{
    NCueSheet sheet;
    sheet.title = disc.GetTitle();
    sheet.artist = disc.GetArtist();
    sheet.files.push_back({ GetBase(out) + QStringLiteral(".bin"), QStringLiteral("BINARY") });
    for(const NDiscInput::NTrack& track : disc.GetTracks())
    {
        const QString kind = track.IsAudio() ? QStringLiteral("AUDIO") : QStringLiteral("MODE%1/2352").arg(track.mode);
        NCueSheet::NTrack line{ track.number, kind, track.title, track.artist, {} };
        if(track.pause > 0)
        {
            line.indexes.push_back({ 0, 0, track.start - track.pause });
        }
        line.indexes.push_back({ 1, 0, track.start });
        sheet.tracks.push_back(std::move(line));
    }
    out.Write(sheet.MakeText().toUtf8());
    NDiscInput::Copy(*disc.Open(), out.AddNeighbor(QStringLiteral("bin")));
}

[[nodiscard]] QString Quote(QString text)
{
    text = text.simplified();
    text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    text.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

[[nodiscard]] QString GetTime(quint64 sectors)
{
    constexpr quint64 SECTORS_IN_MINUTE = 60 * NCueSheet::SECTORS_IN_SECOND;
    const QChar zero(u'0');
    const QString time = QStringLiteral("%1:%2:%3").arg(sectors / SECTORS_IN_MINUTE, 2, 10, zero).arg(sectors % SECTORS_IN_MINUTE / NCueSheet::SECTORS_IN_SECOND, 2, 10, zero).arg(sectors % NCueSheet::SECTORS_IN_SECOND, 2, 10, zero);
    return time;
}

void WriteToc(const NDiscInput& disc, NFileWriter& out)
{
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    const QString image = Quote(GetBase(out) + QStringLiteral(".bin"));
    const auto makeTexts = [](const QString& title, const QString& artist)
    {
        const QString texts = QStringLiteral("  LANGUAGE 0 {\n    TITLE ") + Quote(title) + QStringLiteral("\n    PERFORMER ") + Quote(artist) + QStringLiteral("\n  }\n}\n");
        return texts;
    };
    QString text = tracks.front().IsAudio() ? QStringLiteral("CD_DA\n") : disc.GetKind() != 0 ? QStringLiteral("CD_ROM_XA\n")
                                                                                              : QStringLiteral("CD_ROM\n");
    if(disc.HasTexts())
    {
        text += QStringLiteral("\nCD_TEXT {\n  LANGUAGE_MAP {\n    0 : EN\n  }\n") + makeTexts(disc.GetTitle(), disc.GetArtist());
    }
    for(const NDiscInput::NTrack& track : tracks)
    {
        text += QStringLiteral("\nTRACK ") + (track.IsAudio() ? QStringLiteral("AUDIO") : QStringLiteral("MODE%1_RAW").arg(track.mode)) + QLatin1Char('\n');
        if(disc.HasTexts())
        {
            text += QStringLiteral("CD_TEXT {\n") + makeTexts(track.title, track.artist);
        }
        if(track.IsAudio())
        {
            text += QStringLiteral("FILE ") + image + QLatin1Char(' ') + GetTime(track.start - track.pause) + QLatin1Char(' ') + GetTime(track.pause + track.count) + QLatin1Char('\n');
            text += track.pause > 0 ? QStringLiteral("START ") + GetTime(track.pause) + QLatin1Char('\n') : QString();
        }
        else
        {
            // The data is always at the start of the file.
            text += QStringLiteral("DATAFILE ") + image + QLatin1Char(' ') + GetTime(track.count) + QLatin1Char('\n');
        }
    }
    out.Write(text.toUtf8());
    NDiscInput::Copy(*disc.Open(true), out.AddNeighbor(QStringLiteral("bin"))); // cdrdao expects the high byte of samples first
}

// Each track gets a file, because the disc has a gap between its two parts.
void WriteGdi(const NDiscInput& disc, NFileWriter& out)
{
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    QString text = QStringLiteral("%1\r\n").arg(tracks.size());
    for(size_t index = 0; index < tracks.size(); index++)
    {
        constexpr int DATA = 4;
        const NDiscInput::NTrack& track = tracks[index];
        const QString suffix = QStringLiteral("%1.").arg(track.number, 2, 10, QLatin1Char('0')) + (track.IsAudio() ? QStringLiteral("raw") : QStringLiteral("bin"));
        text += QStringLiteral("%1 %2 %3 %4 ").arg(track.number).arg(track.start).arg(track.IsAudio() ? 0 : DATA).arg(NCdSector::SIZE);
        text += QLatin1Char('"') + GetBase(out) + QLatin1Char('.') + suffix + QStringLiteral("\" 0\r\n");
        NDiscInput::Copy(*disc.OpenTrack(index), out.AddNeighbor(suffix));
    }
    out.Write(text.toUtf8());
}

}

QStringList NCdWriter::GetSuffixes() const
{
    return { QStringLiteral("cue"), TOC, GDI };
}

QList<NPackSlot> NCdWriter::GetSlots(const QString& suffix) const
{
    const QList<NPackSlot> places = NDiscInput::GetSlots(suffix == GDI);
    return places;
}

void NCdWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NDiscInput disc(job, input, job.suffix == GDI);
    if(job.suffix == GDI)
    {
        WriteGdi(disc, out);
    }
    else if(job.suffix == TOC)
    {
        WriteToc(disc, out);
    }
    else
    {
        WriteCue(disc, out);
    }
}

}
