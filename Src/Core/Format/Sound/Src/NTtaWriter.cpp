#include "NTtaWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NSoundInput.h"
#include "NSoundPacker.h"
#include "NTagBuilder.h"
#include "NTtaBlock.h"
#include "NTtaPacker.h"

namespace NoAdZip
{

namespace
{

void AddCrc(NByteBuilder& bytes)
{
    bytes.AddLe(NCrc32::Update(0, bytes.GetBytes().data(), bytes.GetBytes().size()));
}

}

QStringList NTtaWriter::GetSuffixes() const
{
    return { QStringLiteral("tta") };
}

QList<NPackSlot> NTtaWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NTtaWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr unsigned MAX_BITS = 24;
    constexpr quint16 WHOLE_NUMBERS = 1; // the kind of samples
    constexpr size_t CRC_SIZE = 4;
    const NSoundInput sound(job, input);
    NSoundPacker::CheckFormat(sound, NTtaBlock::MAX_CHANNELS, MAX_BITS, job.suffix);
    const NSoundFormat& format = sound.GetFormat();
    if(sound.GetCount() > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint64 frameSize = quint64{ format.rate } * 256 / 245;
    if(frameSize == 0)
    {
        ThrowUnsupported(QStringLiteral("tta: %1 Hz").arg(format.rate));
    }

    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("TTA1"));
    head.AddLe(WHOLE_NUMBERS);
    head.AddLe(static_cast<quint16>(format.channels));
    head.AddLe(static_cast<quint16>(format.GetSampleSize() * 8));
    head.AddLe(format.rate);
    head.AddLe(static_cast<quint32>(sound.GetCount()));
    AddCrc(head);
    out.Write(head.GetBytes());
    const quint64 tablePos = out.GetPos();
    const quint64 frameCount = (sound.GetCount() + frameSize - 1) / frameSize;
    out.Write(std::vector<quint8>(static_cast<size_t>(frameCount + 1) * CRC_SIZE)); // the sizes come last

    const std::vector<quint32> sizes = NSoundPacker::Run(
        sound, static_cast<size_t>(frameSize), [&format](std::span<const qint32> samples, [[maybe_unused]] quint64 number)
        {
            NByteBuilder frame;
            frame.AddBytes(NTtaPacker::Pack(samples, format));
            AddCrc(frame);
            return frame.GetBytes();
        },
        {}, out);
    NByteBuilder table;
    for(const quint32 size : sizes)
    {
        table.AddLe(size);
    }
    AddCrc(table);
    out.WriteAt(tablePos, table.GetBytes());
    out.Write(NTagBuilder::MakeApe(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName())));
}

}
