#include "NAdxWriter.h"

#include "NAdxPacker.h"
#include "NByteBuilder.h"
#include "NPackField.h"
#include "NShortSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 48;

}

QStringList NAdxWriter::GetSuffixes() const
{
    return { QStringLiteral("adx") };
}

bool NAdxWriter::CanPackMany() const
{
    return false;
}

QList<NPackSlot> NAdxWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::ONE_FILE, {}, true, {}, {} } };
}

void NAdxWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    WriteSound(NShortSound(job.GetFile(NPackSlot::MAIN)), input.GetMonitor(), out);
}

// One more block marks the end.
quint64 NAdxWriter::GetSize(const NShortSound& sound)
{
    const quint64 blocks = (sound.GetCount() + NAdxPacker::COUNT - 1) / NAdxPacker::COUNT;
    return HEAD_SIZE + blocks * NAdxPacker::PART_SIZE * sound.GetChannels() + NAdxPacker::PART_SIZE;
}

void NAdxWriter::WriteSound(const NShortSound& sound, const NPackMonitor& monitor, NByteSink& out)
{
    constexpr quint16 MARK = 0x8000;
    constexpr quint8 USUAL = 3;
    constexpr quint8 STEP_BITS = 4;
    constexpr quint8 VERSION = 4;
    constexpr quint64 OWNER_SIZE = 6;
    constexpr quint16 END = 0x8001;
    NByteBuilder head;
    head.AddBe(MARK);
    head.AddBe(quint16{ HEAD_SIZE - sizeof(quint32) });
    head.AddU8(USUAL);
    head.AddU8(NAdxPacker::PART_SIZE);
    head.AddU8(STEP_BITS);
    head.AddU8(NPackField::Fit<quint8>(sound.GetChannels()));
    head.AddBe(sound.GetRate());
    head.AddBe(NPackField::Fit<quint32>(sound.GetCount()));
    head.AddBe(NAdxPacker::CUTOFF);
    head.AddU8(VERSION);
    head.AddU8(0); // not encrypted
    head.Pad(HEAD_SIZE);
    head.SetBytes(HEAD_SIZE - OWNER_SIZE, std::array<quint8, OWNER_SIZE>{ '(', 'c', ')', 'C', 'R', 'I' });
    out.Write(head.GetBytes());

    NAdxPacker packer(sound.GetChannels(), sound.GetRate());
    const size_t blockSize = NAdxPacker::COUNT * sound.GetChannels();
    sound.Read(monitor, [&packer, &out, blockSize](std::span<const qint16> samples) // always whole blocks, except at the end
               {
                   for(size_t pos = 0; pos < samples.size(); pos += blockSize)
                   {
                       out.Write(packer.Pack(samples.subspan(pos, std::min(blockSize, samples.size() - pos))));
                   }
               });
    NByteBuilder end;
    end.AddBe(END);
    end.AddBe(static_cast<quint16>(NAdxPacker::PART_SIZE - sizeof(quint32)));
    end.Pad(NAdxPacker::PART_SIZE);
    out.Write(end.GetBytes());
}

}
