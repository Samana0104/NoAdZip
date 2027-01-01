#include "NMediaDescriptorWriter.h"

#include "NByteBuilder.h"
#include "NCdSector.h"
#include "NDiscInput.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HEADER_SIZE = 88;
constexpr quint32 SESSION_SIZE = 24;
constexpr quint32 ENTRY_SIZE = 80;
constexpr quint32 EXTRA_SIZE = 8;
constexpr quint32 NAME_PLACE_SIZE = 16;

void AddHeader(NByteBuilder& list)
{
    constexpr quint16 VERSION = 0x0301;
    constexpr size_t REST_SIZE = 56;
    list.AddBytes(QByteArrayLiteral("MEDIA DESCRIPTOR"));
    list.AddLe(VERSION);
    list.AddLe(quint16{ 0 }); // a CD
    list.AddLe(quint16{ 1 }); // sessions
    list.AddLe(quint16{ 2 });
    list.AddBytes(QByteArray(REST_SIZE, '\0'));
    list.AddLe(HEADER_SIZE);
    list.AddLe(quint32{ 0 });
}

void AddSession(NByteBuilder& list, const NDiscInput& disc, size_t pointCount)
{
    const size_t trackCount = disc.GetTracks().size();
    list.AddLe(static_cast<quint32>(-static_cast<qint32>(NDiscInput::PAUSE)));
    list.AddLe(static_cast<quint32>(disc.GetEnd()));
    list.AddLe(quint16{ 1 });
    list.AddU8(static_cast<quint8>(pointCount));
    list.AddU8(static_cast<quint8>(pointCount - trackCount));
    list.AddLe(quint16{ 1 });
    list.AddLe(static_cast<quint16>(trackCount));
    list.AddLe(quint32{ 0 });
    list.AddLe(HEADER_SIZE + SESSION_SIZE);
}

}

QStringList NMediaDescriptorWriter::GetSuffixes() const
{
    return { QStringLiteral("mds") };
}

QList<NPackSlot> NMediaDescriptorWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiscInput::GetSlots();
    return places;
}

void NMediaDescriptorWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint8 AUDIO = 0xA9;
    constexpr quint8 ADDRESS_KIND = 0x10;
    constexpr quint8 DATA = 0x04;
    constexpr size_t GAP_SIZE = 18;
    constexpr size_t REST_SIZE = 24;
    const NDiscInput disc(job, input);
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    const std::vector<NDiscInput::NPoint> points = disc.GetContents();
    const quint32 extraStart = HEADER_SIZE + SESSION_SIZE + static_cast<quint32>(points.size()) * ENTRY_SIZE;
    const quint32 namePlace = extraStart + static_cast<quint32>(points.size()) * EXTRA_SIZE;
    NByteBuilder list;
    AddHeader(list);
    AddSession(list, disc, points.size());
    for(size_t index = 0; index < points.size(); index++)
    {
        const NDiscInput::NPoint& point = points[index];
        const auto track = std::ranges::find(tracks, static_cast<int>(point.point), &NDiscInput::NTrack::number);
        const bool isTrack = track != tracks.end();
        list.AddU8(!isTrack ? 0 : static_cast<quint8>(AUDIO + track->mode));
        list.AddU8(0); // no subcode
        list.AddU8(static_cast<quint8>(ADDRESS_KIND | (point.isAudio ? 0 : DATA)));
        list.AddU8(0);
        list.AddU8(point.point);
        list.AddLe(quint32{ 0 });
        list.AddBytes(point.time);
        list.AddLe(isTrack ? extraStart + static_cast<quint32>(index) * EXTRA_SIZE : 0);
        list.AddLe(static_cast<quint16>(isTrack ? NCdSector::SIZE : 0));
        list.AddBytes(QByteArray(GAP_SIZE, '\0'));
        list.AddLe(static_cast<quint32>(isTrack ? track->start : 0));
        list.AddLe(isTrack ? track->start * NCdSector::SIZE : quint64{ 0 });
        list.AddLe(quint32{ isTrack ? 1U : 0U }); // files
        list.AddLe(isTrack ? namePlace : 0);
        list.AddBytes(QByteArray(REST_SIZE, '\0'));
    }
    for(const NDiscInput::NPoint& point : points)
    {
        const auto track = std::ranges::find(tracks, static_cast<int>(point.point), &NDiscInput::NTrack::number);
        const bool isTrack = track != tracks.end();
        const quint64 pause = isTrack && track->number == 1 ? NDiscInput::PAUSE : isTrack ? track->pause
                                                                                          : 0;
        list.AddLe(static_cast<quint32>(pause));
        list.AddLe(static_cast<quint32>(isTrack ? track->count : 0));
    }
    list.AddLe(namePlace + NAME_PLACE_SIZE);
    list.AddLe(quint32{ 0 }); // letters of one byte
    list.AddLe(quint64{ 0 });
    list.AddBytes(QByteArrayLiteral("*.mdf") + '\0'); // the same name as this file
    out.Write(list.GetBytes());
    NDiscInput::Copy(*disc.Open(), out.AddNeighbor(QStringLiteral("mdf")));
}

}
