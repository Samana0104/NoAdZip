#include "NDsdWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NSoundInput.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& bytes)
{
    return QByteArray(reinterpret_cast<const char*>(bytes.GetBytes().data()), static_cast<qsizetype>(bytes.GetBytes().size()));
}

void Copy(NByteSource& source, NByteSink& sink)
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    for(size_t count = source.ReadFully(buffer.data(), buffer.size()); count > 0; count = source.ReadFully(buffer.data(), buffer.size()))
    {
        sink.Write(buffer.data(), count);
    }
}

void WriteDsf(const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint64 SIZE_FIELD = 12; // The place of the tag follows.
    const NDsdFile::NFile file = NDsdFile::Make(sound.GetDsd(), 0, sound.GetCount());
    Copy(*file.open(), out);
    const QByteArray tag = NTagBuilder::MakeId3(sound.GetTags());
    if(!tag.isEmpty())
    {
        NByteBuilder sizes;
        sizes.AddLe(file.size + static_cast<quint64>(tag.size()));
        sizes.AddLe(file.size);
        out.Write(tag);
        out.WriteAt(SIZE_FIELD, sizes.GetBytes());
    }
}

[[nodiscard]] QByteArray MakePart(const QByteArray& name, const QByteArray& content)
{
    NByteBuilder part;
    part.AddBytes(name);
    part.AddBe(static_cast<quint64>(content.size()));
    part.AddBytes(content);
    part.Pad(2);
    const QByteArray bytes = ToBytes(part);
    return bytes;
}

// The names of the speakers that DSF files have for this number of channels
[[nodiscard]] QByteArray MakeChannels(unsigned count)
{
    static const std::array<QByteArray, NDsdFile::MAX_CHANNELS + 1> NAMES{ "", "C000", "SLFTSRGT", "MLFTMRGTC   ", "MLFTMRGTLS  RS  ", "MLFTMRGTC   LS  RS  ", "MLFTMRGTC   LFE LS  RS  " };
    NByteBuilder channels;
    channels.AddBe(static_cast<quint16>(count));
    channels.AddBytes(NAMES[count]);
    const QByteArray bytes = ToBytes(channels);
    return bytes;
}

// Where a track starts
[[nodiscard]] QByteArray MakeMark(const NSoundTrack& track, quint32 rate)
{
    constexpr quint64 MINUTE = 60;
    constexpr quint64 HOUR = 60 * MINUTE;
    const quint64 position = track.start * 8;
    const quint64 seconds = position / rate;
    const QByteArray title = track.title.toUtf8();
    NByteBuilder mark;
    mark.AddBe(static_cast<quint16>(seconds / HOUR));
    mark.AddU8(static_cast<quint8>(seconds % HOUR / MINUTE));
    mark.AddU8(static_cast<quint8>(seconds % MINUTE));
    mark.AddBe(static_cast<quint32>(position % rate));
    mark.AddBe(quint32{ 0 }); // to add to the position
    mark.AddBe(quint16{ 0 }); // the start of a track
    mark.AddBe(quint16{ 0 }); // for all channels
    mark.AddBe(quint16{ 0 });
    mark.AddBe(static_cast<quint32>(title.size()));
    mark.AddBytes(title);
    const QByteArray part = MakePart(QByteArrayLiteral("MARK"), ToBytes(mark));
    return part;
}

void WriteDff(const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint64 PART_HEAD_SIZE = 12;
    constexpr quint32 VERSION = 0x01050000;
    const NDsdSound& dsd = sound.GetDsd();
    NByteBuilder version;
    version.AddBe(VERSION);
    NByteBuilder rate;
    rate.AddBe(dsd.rate);
    const QByteArray plain = QByteArrayLiteral("DSD ") + '\x0E' + QByteArrayLiteral("not compressed\0");
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("FRM8"));
    head.AddBe(quint64{ 0 }); // The size comes last.
    head.AddBytes(QByteArrayLiteral("DSD "));
    head.AddBytes(MakePart(QByteArrayLiteral("FVER"), ToBytes(version)));
    head.AddBytes(MakePart(QByteArrayLiteral("PROP"), QByteArrayLiteral("SND ") + MakePart(QByteArrayLiteral("FS  "), ToBytes(rate)) + MakePart(QByteArrayLiteral("CHNL"), MakeChannels(dsd.channels)) + MakePart(QByteArrayLiteral("CMPR"), plain)));
    head.AddBytes(QByteArrayLiteral("DSD "));
    head.AddBe(dsd.count * dsd.channels);
    out.Write(head.GetBytes());
    Copy(*dsd.open(0), out);
    out.Write(std::vector<quint8>(out.GetPos() % 2));

    QByteArray info;
    for(const auto& [name, tag] : { std::pair("DIAR", "ARTIST"), std::pair("DITI", "TITLE") })
    {
        const QByteArray value = sound.GetTags().Get(QLatin1StringView(tag)).toUtf8();
        if(!value.isEmpty())
        {
            NByteBuilder text;
            text.AddBe(static_cast<quint32>(value.size()));
            text.AddBytes(value);
            info += MakePart(name, ToBytes(text));
        }
    }
    for(const NSoundTrack& track : sound.GetTracks())
    {
        info += MakeMark(track, dsd.rate);
    }
    const QByteArray tag = NTagBuilder::MakeId3(sound.GetTags());
    out.Write(info.isEmpty() ? QByteArray() : MakePart(QByteArrayLiteral("DIIN"), info));
    out.Write(tag.isEmpty() ? QByteArray() : MakePart(QByteArrayLiteral("ID3 "), tag));
    NByteBuilder fileSize;
    fileSize.AddBe(out.GetPos() - PART_HEAD_SIZE);
    out.WriteAt(4, fileSize.GetBytes());
}

}

QStringList NDsdWriter::GetSuffixes() const
{
    return { QStringLiteral("dsf"), QStringLiteral("dff") };
}

QList<NPackSlot> NDsdWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NDsdWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    sound.NeedDsd();
    if(job.suffix == QLatin1StringView("dff"))
    {
        WriteDff(sound, out);
    }
    else
    {
        WriteDsf(sound, out);
        sound.WriteCue(out);
    }
}

}
