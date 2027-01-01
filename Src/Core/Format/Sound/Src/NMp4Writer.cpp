#include "NMp4Writer.h"

#include <QFileInfo>

#include "NAacPackets.h"
#include "NAlacPacker.h"
#include "NByteBuilder.h"
#include "NMp4Sound.h"
#include "NSoundInput.h"
#include "NSoundPacker.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView METHOD{ "method" };
constexpr QLatin1StringView ALAC{ "ALAC" };
constexpr QLatin1StringView AAC{ "AAC" };

// The box that tells a decoder what the packets are
[[nodiscard]] QByteArray MakeStreamBox(const QByteArray& setup, quint32 bitrate)
{
    constexpr quint8 STREAM = 3;
    constexpr quint8 DECODER = 4;
    constexpr quint8 SETUP = 5;
    constexpr quint8 PACKETS = 6;
    constexpr quint8 AAC_KIND = 0x40;
    constexpr quint8 SOUND_KIND = 0x15;
    const auto makePart = [](quint8 kind, const QByteArray& content)
    {
        return QByteArray(1, static_cast<char>(kind)) + QByteArray(1, static_cast<char>(content.size())) + content;
    };
    NByteBuilder decoder;
    decoder.AddBe(AAC_KIND);
    decoder.AddBe(SOUND_KIND);
    decoder.AddBytes(QByteArray(3, '\0')); // the size of a buffer, which is not known
    decoder.AddBe(bitrate);
    decoder.AddBe(bitrate);
    const QByteArray decoderBytes(reinterpret_cast<const char*>(decoder.GetBytes().data()), static_cast<qsizetype>(decoder.GetBytes().size()));
    const QByteArray stream = makePart(STREAM, QByteArray(3, '\0') + makePart(DECODER, decoderBytes + makePart(SETUP, setup)) + makePart(PACKETS, QByteArray(1, '\2')));
    return NMp4Sound::MakeBox("esds", QByteArray(4, '\0') + stream);
}

[[nodiscard]] NMp4Sound::NTrack WriteAlac(const NPackJob& job, const NSoundInput& sound, NFileWriter& out)
{
    constexpr unsigned MAX_BITS = 32;
    NSoundPacker::CheckFormat(sound, NAlacPacker::MAX_CHANNELS, MAX_BITS, QStringLiteral("alac"));
    const NAlacPacker packer(sound.GetFormat(), job.level);
    NMp4Sound::NTrack track;
    track.codec = QByteArrayLiteral("alac");
    track.setup = NMp4Sound::MakeBox("alac", QByteArray(4, '\0') + packer.MakeConfig());
    track.rate = sound.GetFormat().rate;
    track.channels = sound.GetFormat().channels;
    track.bits = packer.GetBits();
    track.blockSize = NAlacPacker::BLOCK_SIZE;
    track.count = sound.GetCount();
    track.sizes = NSoundPacker::Run(
        sound, NAlacPacker::BLOCK_SIZE, [&packer](std::span<const qint32> samples, [[maybe_unused]] quint64 number)
        {
            std::vector<quint8> packed = packer.Pack(samples);
            return packed;
        },
        {}, out);
    return track;
}

[[nodiscard]] NMp4Sound::NTrack WriteAac(const NPackJob& job, const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint8 MAX_LAYOUT = 12;
    constexpr quint32 THOUSAND = 1000;
    const NAacPackets packets(job, sound, MAX_LAYOUT);
    NMp4Sound::NTrack track;
    track.codec = QByteArrayLiteral("mp4a");
    track.setup = MakeStreamBox(packets.MakeSetup(), packets.GetBitrate() * THOUSAND);
    track.rate = packets.GetRate();
    track.channels = static_cast<unsigned>(packets.GetLayout().sources.size());
    track.blockSize = NAacPacker::FRAME_SIZE;
    track.count = packets.GetCount();
    track.skipped = NAacPacker::DELAY;
    track.sizes = packets.Write(out, {});
    return track;
}

}

QStringList NMp4Writer::GetSuffixes() const
{
    return { QStringLiteral("m4a"), QStringLiteral("m4b"), QStringLiteral("m4r") };
}

QList<NPackSlot> NMp4Writer::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NSoundInput::GetSlots();
    places.push_back({ METHOD, NSlotKind::CHOICE, {}, false, { ALAC, AAC }, ALAC });
    places.push_back(NAacPackets::GetRateSlot());
    return places;
}

void NMp4Writer::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    NMp4Sound::Begin(out);
    const bool isLossy = job.values.value(METHOD) == AAC;
    const NMp4Sound::NTrack track = isLossy ? WriteAac(job, sound, out) : WriteAlac(job, sound, out);
    NMp4Sound::Finish(out, track, sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName()));
}

}
