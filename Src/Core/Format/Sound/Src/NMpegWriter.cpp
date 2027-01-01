#include "NMpegWriter.h"

#include "NByteBuilder.h"
#include "NMpegPacker.h"
#include "NSoundInput.h"
#include "NTagBuilder.h"
#include "NWavePacker.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 BITRATE_COUNT = 15;

// The checksum of the first frame
[[nodiscard]] quint16 GetCrc(quint16 crc, std::span<const quint8> data)
{
    constexpr quint16 PATTERN = 0xA001;
    for(const quint8 byte : data)
    {
        crc ^= byte;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = static_cast<quint16>(crc >> 1 ^ ((crc & 1) != 0 ? PATTERN : 0));
        }
    }
    return crc;
}

// The closest rate that MP3 knows. Higher ones than all of them become lower.
[[nodiscard]] NMpegHead FindHead(quint32 rate, unsigned channels)
{
    static constexpr std::array<quint32, 9> RATES{ 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 };
    const auto found = std::ranges::lower_bound(RATES, rate);
    constexpr quint32 DISC_RATE = 44100;
    const quint32 used = found != RATES.end() ? *found : rate % DISC_RATE == 0 ? DISC_RATE
                                                                               : RATES.back();
    NMpegHead head = NMpegHead::Find(used).value_or(NMpegHead());
    head.mode = channels == 1 ? NMpegHead::MONO : NMpegHead::JOINT; // Some players stop if it changes.
    return head;
}

// Uses the closest bit rate that is not lower.
void SetBitrate(NMpegHead& head, quint32 wanted)
{
    for(head.bitrateIndex = 1; head.bitrateIndex + 1 < BITRATE_COUNT && head.GetBitrate() < wanted;)
    {
        head.bitrateIndex++;
    }
}

struct NTotals
{
    quint32 frameCount = 0;
    quint32 size = 0; // of the sound in bytes
    quint32 padding = 0;
    quint16 crc = 0;
};

// The first frame has no sound. It tells players how long the sound is, and where it starts and ends.
[[nodiscard]] std::vector<quint8> MakeInfo(NMpegHead head, const NTotals& totals)
{
    constexpr quint32 ALL_FIELDS = 15;
    constexpr quint32 TABLE_SIZE = 100;
    constexpr quint32 QUALITY = 100;
    constexpr quint8 CONSTANT_RATE = 1;
    constexpr quint32 TONE_UNIT = 100;
    constexpr quint32 MAX_BYTE = 255;
    constexpr int DELAY_BITS = 12;
    constexpr size_t SIZE = 156; // without the head
    const quint32 bitrate = head.GetBitrate();
    head.hasPadding = false;
    while(head.GetFrameSize() < NMpegHead::SIZE + head.GetSideSize() + SIZE)
    {
        head.bitrateIndex++;
    }
    NByteBuilder info;
    const std::array<quint8, NMpegHead::SIZE> start = head.Store();
    info.AddBytes(std::span<const quint8>(start));
    info.AddBytes(QByteArray(static_cast<qsizetype>(head.GetSideSize()), '\0'));
    info.AddBytes(QByteArrayLiteral("Info"));
    info.AddBe(ALL_FIELDS);
    info.AddBe(totals.frameCount);
    info.AddBe(static_cast<quint32>(totals.size + head.GetFrameSize()));
    for(quint32 part = 0; part < TABLE_SIZE; part++)
    {
        info.AddBe(static_cast<quint8>(part * (MAX_BYTE + 1) / TABLE_SIZE));
    }
    info.AddBe(QUALITY);
    info.AddBytes(QByteArrayLiteral("LAME NoAd")); // Players only read the rest if it starts with the encoder that invented it.
    info.AddBe(CONSTANT_RATE);
    info.AddBe(static_cast<quint8>(std::min(MAX_BYTE, head.GetRate() / 2 / TONE_UNIT)));
    info.AddBytes(QByteArray(4 + 2 + 2 + 1, '\0')); // the loudness, which is not known
    info.AddBe(static_cast<quint8>(std::min(MAX_BYTE, bitrate)));
    const quint32 places = NMpegPacker::DELAY << DELAY_BITS | totals.padding;
    info.AddBe(static_cast<quint8>(places >> 16));
    info.AddBe(static_cast<quint16>(places));
    info.AddBytes(QByteArray(1 + 1 + 2, '\0'));
    info.AddBe(static_cast<quint32>(totals.size + head.GetFrameSize()));
    info.AddBe(totals.crc);
    info.AddBe(GetCrc(0, info.GetBytes()));
    std::vector<quint8> frame = info.GetBytes();
    frame.resize(head.GetFrameSize());
    return frame;
}

}

QStringList NMpegWriter::GetSuffixes() const
{
    return { QStringLiteral("mp3") };
}

QList<NPackSlot> NMpegWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NSoundInput::GetSlots();
    places.push_back(NWavePacker::GetRateSlot({ 64, 96, 128, 160, 192, 224, 256, 320 }));
    return places;
}

void NMpegWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t FRAMES_IN_RUN = 64;
    const NSoundInput sound(job, input);
    sound.NeedSamples();
    const NSoundFormat& format = sound.GetFormat();
    const unsigned channels = std::min(format.channels, 2U);
    NMpegHead head = FindHead(format.rate, channels);
    const quint32 bitrate = NWavePacker::GetBitrate(job);
    SetBitrate(head, bitrate > 0 ? bitrate : NWavePacker::GetUsualBitrate(job.level, channels, head.GetRate()));

    const quint64 count = NWaveReader::GetCount(sound.GetCount(), format.rate, head.GetRate());
    NWavePacker::NPlan plan;
    plan.frameSize = head.GetCount();
    // Some players do not open a file with fewer frames.
    plan.frameCount = std::max<quint64>(2, (count + NMpegPacker::DELAY + NMpegPacker::DECODER_DELAY + plan.frameSize - 1) / plan.frameSize);
    plan.framesInRun = FRAMES_IN_RUN;
    plan.lead = NMpegPacker::LEAD;
    plan.before = NMpegPacker::BEFORE;
    plan.after = NMpegPacker::AFTER;
    if(plan.frameCount * NMpegHead::MAX_FRAME_SIZE > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }

    out.Write(NTagBuilder::MakeId3(sound.GetTags()));
    const quint64 infoPos = out.GetPos();
    out.Write(MakeInfo(head, {}));
    NTotals totals;
    totals.frameCount = static_cast<quint32>(plan.frameCount);
    totals.padding = static_cast<quint32>(plan.frameCount * plan.frameSize - NMpegPacker::DELAY - count);
    NWaveReader reader(sound.Open(), format, channels, head.GetRate());
    const NMpegPacker packer(head);
    NWavePacker::Run(
        reader, plan, [&packer](std::span<const float> samples, quint64 firstFrame, size_t frameCount)
        {
            NWavePacker::NPackets frames = packer.Pack(samples, firstFrame, frameCount);
            return frames;
        },
        [&out, &totals](NWavePacker::NPackets&& frames)
        {
            for(const std::vector<quint8>& frame : frames)
            {
                out.Write(frame);
                totals.size += static_cast<quint32>(frame.size());
                totals.crc = GetCrc(totals.crc, frame);
            }
        });
    out.WriteAt(infoPos, MakeInfo(head, totals));
    sound.WriteCue(out);
}

}
