#include "NOggWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NFileWriter.h"
#include "NOggPages.h"
#include "NOpusPacker.h"
#include "NSoundInput.h"
#include "NSoundSpeakers.h"
#include "NTagBuilder.h"
#include "NVorbisPacker.h"
#include "NWavePacker.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView OPUS{ "opus" };

// How each channel of the sound is stored. Sound that cannot be stored is mixed to two channels.
[[nodiscard]] std::vector<size_t> GetOrder(const NSoundFormat& format)
{
    if(format.channels == 1)
    {
        return { 0 };
    }
    const quint32 speakers = NSoundSpeakers::Get(format);
    std::optional<std::vector<size_t>> order;
    if(static_cast<unsigned>(std::popcount(speakers)) == format.channels)
    {
        order = NSoundSpeakers::FindOggOrder(speakers);
    }
    return order.value_or(std::vector<size_t>{ 0, 1 });
}

}

QStringList NOggWriter::GetSuffixes() const
{
    return { QStringLiteral("ogg"), QStringLiteral("oga"), OPUS };
}

QList<NPackSlot> NOggWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NSoundInput::GetSlots();
    places.push_back(NWavePacker::GetRateSlot({ 64, 96, 128, 160, 192, 256, 320 }));
    return places;
}

void NOggWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    sound.NeedSamples();
    if(job.suffix == OPUS)
    {
        WriteOpus(job, sound, out);
        return;
    }
    WriteVorbis(job, sound, out);
}

void NOggWriter::WriteVorbis(const NPackJob& job, const NSoundInput& sound, NFileWriter& out)
{
    constexpr size_t FRAMES_IN_RUN = 64;
    constexpr quint32 MAX_RATE = 192000;
    const NSoundFormat& format = sound.GetFormat();
    const quint32 rate = std::min(format.rate, MAX_RATE);
    const std::vector<size_t> order = GetOrder(format);
    quint32 bitrate = NWavePacker::GetBitrate(job);
    if(bitrate == 0)
    {
        bitrate = NWavePacker::GetUsualBitrate(job.level, order.size(), rate);
    }
    const NVorbisPacker packer(rate, order, bitrate);
    const quint64 count = NWaveReader::GetCount(sound.GetCount(), format.rate, rate);

    NByteBuilder texts;
    texts.AddBytes(QByteArrayLiteral("\x03vorbis"));
    texts.AddBytes(NTagBuilder::MakeVorbis(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName()), true));
    texts.AddLe(quint8{ 1 });
    NOggPages pages(out);
    pages.Add(packer.GetBooks().MakeHead(bitrate * 1000), 0);
    pages.EndPage();
    pages.Add(texts.GetBytes(), 0);
    pages.Add(packer.GetBooks().MakeSetup(), 0);
    pages.EndPage();

    NWavePacker::NPlan plan;
    plan.frameSize = packer.GetFrameSize();
    plan.frameCount = (count + plan.frameSize - 1) / plan.frameSize + 1;
    plan.framesInRun = FRAMES_IN_RUN;
    plan.before = packer.GetBefore();
    plan.after = plan.frameSize;
    NWaveReader reader(sound.Open(), format, static_cast<unsigned>(order.size()), rate);
    quint64 position = 0;
    size_t lastSize = 0;
    NWavePacker::Run(
        reader, plan, [&packer](std::span<const float> samples, quint64 firstFrame, size_t frameCount)
        {
            NWavePacker::NPackets packets = packer.Pack(samples, firstFrame, frameCount);
            return packets;
        },
        [&](NWavePacker::NPackets&& packets)
        {
            for(const std::vector<quint8>& packet : packets)
            {
                constexpr size_t PART = 4; // of a block that reaches into the next one
                if(lastSize > 0 && position >= count)
                {
                    return; // Short blocks at the end can be too many.
                }
                const size_t size = packer.GetBlockSize(packet);
                position += lastSize == 0 ? 0 : (lastSize + size) / PART;
                lastSize = size;
                if(position >= count)
                {
                    pages.EndPage(); // Some players only cut the last packet if it has a page of its own.
                }
                pages.Add(packet, std::min(position, count));
            }
        });
    pages.Finish(count);
}

void NOggWriter::WriteOpus(const NPackJob& job, const NSoundInput& sound, NFileWriter& out)
{
    constexpr size_t FRAMES_IN_RUN = 100;
    constexpr quint32 LEAST_BITRATE = 24; // for each channel
    const NSoundFormat& format = sound.GetFormat();
    const std::vector<size_t> order = GetOrder(format);
    quint32 bitrate = NWavePacker::GetBitrate(job);
    if(bitrate == 0)
    {
        // It needs less than the others for the same quality.
        bitrate = NWavePacker::GetUsualBitrate(job.level, order.size(), format.rate) * 3 / 4;
        bitrate = std::max(bitrate, LEAST_BITRATE * static_cast<quint32>(order.size()));
    }
    const NOpusPacker packer(order, format.rate, bitrate);
    const quint64 end = NOpusPacker::LEAD + NWaveReader::GetCount(sound.GetCount(), format.rate, NOpusPacker::RATE);

    NByteBuilder texts;
    texts.AddBytes(QByteArrayLiteral("OpusTags"));
    texts.AddBytes(NTagBuilder::MakeVorbis(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName()), true));
    NOggPages pages(out);
    pages.Add(packer.MakeHead(), 0);
    pages.EndPage();
    pages.Add(texts.GetBytes(), 0);
    pages.EndPage();

    NWavePacker::NPlan plan;
    plan.frameSize = NOpusPacker::FRAME_SIZE;
    plan.frameCount = (end + plan.frameSize - 1) / plan.frameSize;
    plan.framesInRun = FRAMES_IN_RUN;
    plan.lead = NOpusPacker::LEAD;
    plan.before = NOpusPacker::BEFORE;
    plan.after = NOpusPacker::AFTER;
    NWaveReader reader(sound.Open(), format, static_cast<unsigned>(order.size()), NOpusPacker::RATE);
    quint64 position = 0;
    NWavePacker::Run(
        reader, plan, [&packer](std::span<const float> samples, [[maybe_unused]] quint64 firstFrame, size_t frameCount)
        {
            NWavePacker::NPackets packets = packer.Pack(samples, frameCount);
            return packets;
        },
        [&](NWavePacker::NPackets&& packets)
        {
            for(const std::vector<quint8>& packet : packets)
            {
                position += NOpusPacker::FRAME_SIZE;
                pages.Add(packet, std::min(position, end));
            }
        });
    pages.Finish(end);
}

}
