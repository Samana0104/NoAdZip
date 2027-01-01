#include "NCsoWriter.h"

#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NDeflateEncoder.h"
#include "NDiskLayout.h"
#include "NIsoWriter.h"
#include "NLz4Encoder.h"

namespace NoAdZip
{

QStringList NCsoWriter::GetSuffixes() const
{
    return { QStringLiteral("cso"), QStringLiteral("zso") };
}

QList<NPackSlot> NCsoWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NCsoWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NCsoWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t BLOCK_SIZE = 2048;
    constexpr quint32 HEADER_SIZE = 24;
    constexpr quint32 IS_STORED = 0x80000000;
    const bool isLz4 = job.suffix == QLatin1StringView("zso");
    const NPackLayout disc = NDiskLayout::IsImage(job.items) ? NDiskLayout::Make(job, NDiskTable::NONE, false) : NIsoWriter::MakeLayout(job.items);
    const quint64 blockCount = (disc.GetSize() + BLOCK_SIZE - 1) / BLOCK_SIZE;
    // Places have 31 bits. For large discs they count in larger steps. Incompressible data can add a bit for each block.
    const quint64 maxSize = HEADER_SIZE + (blockCount + 1) * sizeof(quint32) + disc.GetSize();
    quint8 shift = 0;
    while(((maxSize + (blockCount << shift)) >> shift) >= IS_STORED)
    {
        shift++;
    }
    NByteBuilder header;
    header.AddBytes(isLz4 ? QByteArrayLiteral("ZISO") : QByteArrayLiteral("CISO"));
    header.AddLe(HEADER_SIZE);
    header.AddLe(disc.GetSize());
    header.AddLe(static_cast<quint32>(BLOCK_SIZE));
    header.AddU8(1); // version
    header.AddU8(shift);
    header.AddLe(quint16{ 0 });
    out.Write(header.GetBytes());
    out.Write(std::vector<quint8>((blockCount + 1) * sizeof(quint32)));

    const auto align = [&out, shift]
    {
        out.Write(std::vector<quint8>((0 - out.GetPos()) % (quint64{ 1 } << shift)));
    };
    NByteBuilder places;
    const NSourcePtr source = disc.Open(input);
    const auto pack = [isLz4, level = job.level](std::span<const quint8> block)
    {
        const std::vector<quint8> packed = isLz4 ? NLz4Encoder::PackBlock(block, level) : NDeflateEncoder::Pack(block, 0, true, level);
        return packed;
    };
    const auto use = [&](std::span<const quint8> block, std::vector<quint8>& packed)
    {
        align();
        places.AddLe(static_cast<quint32>(out.GetPos() >> shift) | (packed.empty() ? IS_STORED : 0));
        out.Write(packed.empty() ? block : std::span<const quint8>(packed));
    };
    NChunkPacker::Run(*source, BLOCK_SIZE, nullptr, pack, use);
    align();
    places.AddLe(static_cast<quint32>(out.GetPos() >> shift));
    out.WriteAt(HEADER_SIZE, places.GetBytes());
}

}
