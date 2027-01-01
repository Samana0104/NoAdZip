#include "NCloneCdWriter.h"

#include "NCdText.h"
#include "NDiscInput.h"

namespace NoAdZip
{

namespace
{

// The table of contents of the disc
[[nodiscard]] QString MakeEntries(const NDiscInput& disc)
{
    constexpr int DATA = 4;
    constexpr qint64 SECTORS_IN_SECOND = 75;
    QString text;
    int number = 0;
    for(const NDiscInput::NPoint& point : disc.GetContents())
    {
        const qint64 frame = (point.time[0] * qint64{ 60 } + point.time[1]) * SECTORS_IN_SECOND + point.time[2];
        text += QStringLiteral("[Entry %1]\r\nSession=1\r\nPoint=0x%2\r\nADR=0x01\r\nControl=0x%3\r\nTrackNo=0\r\n").arg(number).arg(point.point, 2, 16, QLatin1Char('0')).arg(point.isAudio ? 0 : DATA, 2, 16, QLatin1Char('0'));
        text += QStringLiteral("AMin=0\r\nASec=0\r\nAFrame=0\r\nALBA=-150\r\nZero=0\r\n");
        text += QStringLiteral("PMin=%1\r\nPSec=%2\r\nPFrame=%3\r\nPLBA=%4\r\n").arg(point.time[0]).arg(point.time[1]).arg(point.time[2]).arg(frame - static_cast<qint64>(NDiscInput::PAUSE));
        number++;
    }
    for(const NDiscInput::NTrack& track : disc.GetTracks())
    {
        text += QStringLiteral("[TRACK %1]\r\nMODE=%2\r\n").arg(track.number).arg(track.mode);
        text += track.pause > 0 ? QStringLiteral("INDEX 0=%1\r\n").arg(track.start - track.pause) : QString();
        text += QStringLiteral("INDEX 1=%1\r\n").arg(track.start);
    }
    return text;
}

}

QStringList NCloneCdWriter::GetSuffixes() const
{
    return { QStringLiteral("ccd") };
}

QList<NPackSlot> NCloneCdWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiscInput::GetSlots();
    return places;
}

void NCloneCdWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t MARK_COUNT = 3;
    const NDiscInput disc(job, input);
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    const QByteArray packs = disc.HasTexts() ? disc.MakeTexts() : QByteArray();
    QString text = QStringLiteral("[CloneCD]\r\nVersion=3\r\n[Disc]\r\nTocEntries=%1\r\nSessions=1\r\nDataTracksScrambled=0\r\nCDTextLength=%2\r\n").arg(tracks.size() + MARK_COUNT).arg(packs.size());
    if(!packs.isEmpty())
    {
        text += QStringLiteral("[CDText]\r\nEntries=%1\r\n").arg(packs.size() / NCdText::PACK_SIZE);
        for(qsizetype index = 0; index * NCdText::PACK_SIZE < packs.size(); index++)
        {
            const QByteArray pack = packs.sliced(index * NCdText::PACK_SIZE, NCdText::SHORT_PACK_SIZE);
            text += QStringLiteral("Entry %1=").arg(index) + QString::fromLatin1(pack.toHex(' ')) + QStringLiteral("\r\n");
        }
    }
    text += QStringLiteral("[Session 1]\r\nPreGapMode=%1\r\nPreGapSubC=0\r\n").arg(tracks.front().mode);
    text += MakeEntries(disc);
    out.Write(text.toLatin1());
    NDiscInput::Copy(*disc.Open(), out.AddNeighbor(QStringLiteral("img")));
}

}
