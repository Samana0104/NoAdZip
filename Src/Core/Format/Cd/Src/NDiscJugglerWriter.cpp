#include "NDiscJugglerWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NCdSector.h"
#include "NDiscInput.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 VERSION = 0x80000004;

// Most fields are not known. They stay zero.
void AddTrack(NByteBuilder& list, const NDiscInput::NTrack& track, const QByteArray& path)
{
    constexpr quint32 WHOLE_SECTORS = 2;
    constexpr quint32 DATA = 4;
    static const QByteArray MARK = QByteArray::fromHex("000001000000ffffffff");
    const bool isFirst = track.number == 1;
    // The image starts with the pause of the first track, which is not on the disc.
    const quint64 pause = isFirst ? NDiscInput::PAUSE : track.pause;
    const quint32 total = static_cast<quint32>(pause + track.count);
    list.AddLe(quint32{ 0 });
    list.AddBytes(MARK + MARK);
    list.AddLe(quint32{ 0 });
    list.AddU8(static_cast<quint8>(path.size()));
    list.AddBytes(path);
    list.AddBytes(QByteArray(19, '\0'));
    list.AddLe(quint32{ 0 });
    list.AddLe(quint16{ 2 }); // the pause and the track
    list.AddLe(static_cast<quint32>(pause));
    list.AddLe(static_cast<quint32>(track.count));
    list.AddBytes(QByteArray(6, '\0'));
    list.AddLe(quint32{ track.mode });
    list.AddLe(quint32{ 0 });
    list.AddLe(quint32{ 0 }); // the session
    list.AddLe(static_cast<quint32>(track.number - 1));
    list.AddLe(static_cast<quint32>(isFirst ? 0 : track.start - pause));
    list.AddLe(total);
    list.AddBytes(QByteArray(16, '\0'));
    list.AddLe(WHOLE_SECTORS);
    list.AddLe(track.IsAudio() ? 0 : DATA);
    list.AddU8(0);
    list.AddLe(total);
    list.AddBytes(QByteArray(20, '\0'));
}

}

QStringList NDiscJugglerWriter::GetSuffixes() const
{
    return { QStringLiteral("cdi") };
}

QList<NPackSlot> NDiscJugglerWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiscInput::GetSlots();
    return places;
}

void NDiscJugglerWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 MODE_1_DISC = 1;
    constexpr quint32 MODE_2_DISC = 2;
    constexpr qsizetype MAX_PATH = 255;
    const NDiscInput disc(job, input);
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    out.Write(disc.MakeFirstPause());
    NDiscInput::Copy(*disc.Open(), out);
    const quint64 listStart = out.GetPos();
    const QByteArray path = QFileInfo(out.GetPath()).fileName().toUtf8().left(MAX_PATH);
    NByteBuilder list;
    list.AddLe(quint16{ 1 }); // sessions
    list.AddLe(static_cast<quint16>(tracks.size()));
    for(const NDiscInput::NTrack& track : tracks)
    {
        AddTrack(list, track, path);
    }
    list.AddLe(tracks.front().IsAudio() ? 0 : disc.GetKind() == 0 ? MODE_1_DISC
                                                                  : MODE_2_DISC);
    list.AddLe(quint64{ 0 });
    list.AddLe(VERSION);
    list.AddLe(static_cast<quint32>(listStart));
    out.Write(list.GetBytes());
}

}
