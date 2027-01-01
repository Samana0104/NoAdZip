#include "NAacWriter.h"

#include "NAacPackets.h"
#include "NMsbBitWriter.h"
#include "NSoundInput.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 MAX_LAYOUT = 7; // The head has no room for higher numbers.

// What stands in front of each packet
[[nodiscard]] std::vector<quint8> MakeHead(const NAacSetup& setup, quint8 layout, size_t size)
{
    constexpr size_t HEAD_SIZE = 7;
    NMsbBitWriter out;
    out.Write(0xFFF, 12);
    out.Write(0, 1 + 2); // MPEG 4
    out.Write(1, 1);     // no checksum
    out.Write(setup.profile - 1U, 2);
    out.Write(setup.rateIndex, 4);
    out.Write(0, 1);
    out.Write(layout, 3);
    out.Write(0, 4);
    out.Write(static_cast<quint32>(size + HEAD_SIZE), 13);
    out.Write(0x7FF, 11); // The packets have different sizes.
    out.Write(0, 2);      // one packet
    out.Align();
    std::vector<quint8> head = out.TakeBytes();
    return head;
}

}

QStringList NAacWriter::GetSuffixes() const
{
    return { QStringLiteral("aac") };
}

QList<NPackSlot> NAacWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NSoundInput::GetSlots();
    places.push_back(NAacPackets::GetRateSlot());
    return places;
}

void NAacWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    const NAacPackets packets(job, sound, MAX_LAYOUT);
    out.Write(NTagBuilder::MakeId3(sound.GetTags()));
    const NAacPacker::NLayout& layout = packets.GetLayout();
    static_cast<void>(packets.Write(out, [&layout](size_t size)
                                    {
                                        std::vector<quint8> head = MakeHead(layout.setup, layout.number, size);
                                        return head;
                                    }));
    sound.WriteCue(out);
}

}
