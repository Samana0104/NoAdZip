#include "NWavpackWriter.h"

#include <QFileInfo>

#include "NSoundInput.h"
#include "NSoundPacker.h"
#include "NSoundSpeakers.h"
#include "NTagBuilder.h"
#include "NWavpackPacker.h"

namespace NoAdZip
{

QStringList NWavpackWriter::GetSuffixes() const
{
    return { QStringLiteral("wv") };
}

QList<NPackSlot> NWavpackWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NWavpackWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    NSoundFormat format;
    quint64 count = 0;
    NSourcePtr source;
    if(sound.HasDsd())
    {
        const NDsdSound& dsd = sound.GetDsd();
        format.isDsd = true;
        format.bits = 8;
        format.channels = dsd.channels;
        format.rate = dsd.rate / 8;
        count = dsd.count;
        source = dsd.open(0);
    }
    else
    {
        format = sound.GetFormat();
        count = sound.GetCount();
        source = sound.Open();
    }
    if(format.channels > NWavpackPacker::MAX_CHANNELS)
    {
        ThrowUnsupported(QStringLiteral("wv: %1").arg(format.channels));
    }
    format.bits = format.GetSampleSize() * 8;
    format.speakers = NSoundSpeakers::Get(format);
    const NWavpackPacker packer(format, job.level, count);
    static_cast<void>(NSoundPacker::Run(
        std::move(source), format, packer.GetBlockSize(), [&packer](std::span<const qint32> samples, quint64 number)
        {
            std::vector<quint8> packed = packer.Pack(samples, number);
            return packed;
        },
        {}, out));
    if(count == 0)
    {
        out.Write(packer.Pack({}, 0)); // A file needs a block that tells what the sound is.
    }
    out.Write(NTagBuilder::MakeApe(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName())));
}

}
