#include "NNeroWriter.h"

#include "NByteBuilder.h"
#include "NCdSector.h"
#include "NDiscInput.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 END = 0xAA; // the number of the end of the disc

void AddPart(NByteBuilder& list, const QByteArray& name, const NByteBuilder& content)
{
    list.AddBytes(name);
    list.AddBe(static_cast<quint32>(content.GetBytes().size()));
    list.AddBytes(content.GetBytes());
}

// Where the tracks start on the disc
[[nodiscard]] NByteBuilder MakeStarts(const NDiscInput& disc)
{
    constexpr quint8 DATA = 0x41;
    constexpr quint8 AUDIO = 0x01;
    NByteBuilder starts;
    const auto add = [&starts](const NDiscInput::NTrack& track, quint8 number, quint8 index, qint64 sector)
    {
        starts.AddU8(track.IsAudio() ? AUDIO : DATA);
        starts.AddU8(number);
        starts.AddU8(index);
        starts.AddU8(0);
        starts.AddBe(static_cast<quint32>(sector));
    };
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    constexpr qint64 BEFORE = -static_cast<qint64>(NDiscInput::PAUSE);
    add(tracks.front(), 0, 0, BEFORE);
    for(const NDiscInput::NTrack& track : tracks)
    {
        const quint8 number = static_cast<quint8>(track.number / 10 << 4 | track.number % 10);
        const qint64 start = static_cast<qint64>(track.start);
        add(track, number, 0, track.number == 1 ? BEFORE : start - static_cast<qint64>(track.pause));
        add(track, number, 1, start);
    }
    add(tracks.back(), END, 1, static_cast<qint64>(disc.GetEnd()));
    return starts;
}

// Where the tracks are in the file
[[nodiscard]] NByteBuilder MakePlaces(const NDiscInput& disc)
{
    constexpr size_t CATALOG_SIZE = 14;
    constexpr size_t CODE_SIZE = 12;
    constexpr quint8 AUDIO = 7;
    constexpr quint8 MODE_1 = 5;
    constexpr quint8 MODE_2 = 6;
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    NByteBuilder rest;
    rest.AddBytes(QByteArray(CATALOG_SIZE, '\0'));
    rest.AddU8(disc.GetKind());
    rest.AddU8(1);
    rest.AddU8(static_cast<quint8>(tracks.front().number));
    rest.AddU8(static_cast<quint8>(tracks.back().number));
    for(const NDiscInput::NTrack& track : tracks)
    {
        rest.AddBytes(QByteArray(CODE_SIZE, '\0'));
        rest.AddBe(static_cast<quint16>(NCdSector::SIZE));
        rest.AddU8(track.IsAudio() ? AUDIO : track.mode == 1 ? MODE_1
                                                             : MODE_2);
        rest.AddU8(0);
        rest.AddBe(quint16{ 1 });
        rest.AddBe((track.start - track.pause) * NCdSector::SIZE);
        rest.AddBe(track.start * NCdSector::SIZE);
        rest.AddBe((track.start + track.count) * NCdSector::SIZE);
    }
    NByteBuilder places;
    places.AddLe(static_cast<quint32>(rest.GetBytes().size() + sizeof(quint32) * 2));
    places.AddBytes(rest.GetBytes());
    return places;
}

}

QStringList NNeroWriter::GetSuffixes() const
{
    return { QStringLiteral("nrg") };
}

QList<NPackSlot> NNeroWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiscInput::GetSlots();
    return places;
}

void NNeroWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NDiscInput disc(job, input);
    NDiscInput::Copy(*disc.Open(), out);
    const quint64 listStart = out.GetPos();
    NByteBuilder list;
    AddPart(list, QByteArrayLiteral("CUEX"), MakeStarts(disc));
    AddPart(list, QByteArrayLiteral("DAOX"), MakePlaces(disc));
    if(disc.HasTexts())
    {
        NByteBuilder texts;
        texts.AddBytes(disc.MakeTexts());
        AddPart(list, QByteArrayLiteral("CDTX"), texts);
    }
    NByteBuilder count;
    count.AddBe(static_cast<quint32>(disc.GetTracks().size()));
    AddPart(list, QByteArrayLiteral("SINF"), count);
    NByteBuilder medium;
    medium.AddBe(quint32{ 1 }); // a CD
    AddPart(list, QByteArrayLiteral("MTYP"), medium);
    AddPart(list, QByteArrayLiteral("END!"), {});
    list.AddBytes(QByteArrayLiteral("NER5"));
    list.AddBe(listStart);
    out.Write(list.GetBytes());
}

}
