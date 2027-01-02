#include "NGameDiscWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NGameCubeWriter.h"
#include "NWiaPacker.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView IMAGE{ "discImage" };

void WriteGcz(NByteSource& source, quint64 imageSize, NPackLevel level, NFileWriter& out)
{
    constexpr quint32 MAGIC = 0xB10BC001;
    constexpr size_t BLOCK_SIZE = 16 * 1024;
    constexpr quint64 IS_STORED = 1ULL << 63;
    constexpr quint64 HEADER_SIZE = 32;
    constexpr quint64 WII_MAGIC_POS = 0x18;
    constexpr quint32 WII_MAGIC = 0x5D1C9EA3;
    const quint64 blockCount = (imageSize + BLOCK_SIZE - 1) / BLOCK_SIZE;
    const quint64 tableSize = blockCount * (sizeof(quint64) + sizeof(quint32));
    out.Write(std::vector<quint8>(HEADER_SIZE + tableSize));
    const quint64 dataStart = out.GetPos();
    NByteBuilder places;
    NByteBuilder sums;
    bool isWii = false;
    const auto pack = [level](std::span<const quint8> block)
    {
        std::vector<quint8> whole(block.begin(), block.end());
        whole.resize(BLOCK_SIZE); // all blocks have the same size
        const std::vector<quint8> packed = NZlibEncoder::Pack(whole, level);
        return packed;
    };
    const auto use = [&](std::span<const quint8> block, std::vector<quint8>& packed)
    {
        if(places.GetBytes().empty() && block.size() > WII_MAGIC_POS + sizeof(quint32))
        {
            isWii = qFromBigEndian<quint32>(block.data() + WII_MAGIC_POS) == WII_MAGIC;
        }
        std::vector<quint8> whole(block.begin(), block.end());
        whole.resize(BLOCK_SIZE);
        const std::vector<quint8>& stored = packed.empty() ? whole : packed;
        places.AddLe((out.GetPos() - dataStart) | (packed.empty() ? IS_STORED : 0));
        sums.AddLe(NZlibEncoder::UpdateAdler(1, stored));
        out.Write(stored);
    };
    NChunkPacker::Run(source, BLOCK_SIZE, nullptr, pack, use);
    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddLe(quint32{ isWii ? 1U : 0U });
    header.AddLe(out.GetPos() - dataStart);
    header.AddLe(imageSize);
    header.AddLe(static_cast<quint32>(BLOCK_SIZE));
    header.AddLe(static_cast<quint32>(blockCount));
    header.AddBytes(places.GetBytes());
    header.AddBytes(sums.GetBytes());
    out.WriteAt(0, header.GetBytes());
}

// Leaves out blocks of zeros.
void WriteCiso(NByteSource& source, quint64 imageSize, NFileWriter& out)
{
    constexpr size_t HEADER_SIZE = 32 * 1024;
    constexpr size_t MAP_START = 8;
    constexpr size_t BLOCK_SIZE = 2 * 1024 * 1024;
    if(imageSize > (HEADER_SIZE - MAP_START) * BLOCK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    out.Write(std::vector<quint8>(HEADER_SIZE));
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("CISO"));
    header.AddLe(static_cast<quint32>(BLOCK_SIZE));
    std::vector<quint8> block(BLOCK_SIZE);
    for(quint64 left = imageSize; left > 0;)
    {
        const size_t size = static_cast<size_t>(std::min<quint64>(left, BLOCK_SIZE));
        std::ranges::fill(block, quint8{ 0 });
        source.ReadExact(block.data(), size);
        const bool isEmpty = std::ranges::all_of(block, [](quint8 value)
                                                 {
                                                     return value == 0;
                                                 });
        header.AddU8(isEmpty ? 0 : 1);
        out.Write(isEmpty ? std::span<const quint8>() : std::span<const quint8>(block));
        left -= size;
    }
    out.WriteAt(0, header.GetBytes());
}

// Only for discs of the Wii
void WriteUsb(NByteSource& source, quint64 imageSize, NFileWriter& out)
{
    constexpr quint8 SECTOR_BITS = 9;
    constexpr quint8 BLOCK_BITS = 21;
    constexpr size_t SECTOR_SIZE = 1U << SECTOR_BITS;
    constexpr size_t BLOCK_SIZE = 1U << BLOCK_BITS;
    constexpr size_t COPY_SIZE = 0x100;
    constexpr quint64 DISC_SIZE = 143432ULL * 2 * 0x8000;
    constexpr quint8 FIRST_DISC = 1;
    if(imageSize > DISC_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    out.Write(std::vector<quint8>(BLOCK_SIZE));
    NByteBuilder list;
    std::vector<quint8> block(BLOCK_SIZE);
    quint16 next = 1;
    for(quint64 left = imageSize; left > 0;)
    {
        const size_t size = static_cast<size_t>(std::min<quint64>(left, BLOCK_SIZE));
        std::ranges::fill(block, quint8{ 0 });
        source.ReadExact(block.data(), size);
        if(list.GetBytes().empty())
        {
            list.AddBytes(std::span(block).first(COPY_SIZE));
        }
        const bool isEmpty = std::ranges::all_of(block, [](quint8 value)
                                                 {
                                                     return value == 0;
                                                 });
        list.AddBe(isEmpty ? quint16{ 0 } : next);
        next += isEmpty ? 0 : 1;
        out.Write(isEmpty ? std::span<const quint8>() : std::span<const quint8>(block));
        left -= size;
    }
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("WBFS"));
    header.AddBe(static_cast<quint32>(out.GetPos() / SECTOR_SIZE));
    header.AddU8(SECTOR_BITS);
    header.AddU8(BLOCK_BITS);
    header.AddLe(quint16{ 0 });
    header.AddU8(FIRST_DISC);
    header.Pad(SECTOR_SIZE);
    header.AddBytes(list.GetBytes());
    out.WriteAt(0, header.GetBytes());
}

}

QStringList NGameDiscWriter::GetSuffixes() const
{
    return { QStringLiteral("gcz"), QStringLiteral("ciso"), QStringLiteral("rvz"), QStringLiteral("wia"), QStringLiteral("wbfs") };
}

QList<NPackSlot> NGameDiscWriter::GetSlots(const QString& suffix) const
{
    // A whole disc, or the files for one
    QList<NPackSlot> places{ { IMAGE, NSlotKind::ONE_FILE, { QStringLiteral("*.gcm"), QStringLiteral("*.iso"), QStringLiteral("*.raw") }, false, {}, {} } };
    for(NPackSlot place : NGameCubeWriter().GetSlots(suffix))
    {
        place.isRequired = false;
        places.push_back(place);
    }
    return places;
}

bool NGameDiscWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NGameDiscWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem* const image = job.FindFile(IMAGE);
    NPackLayout disc;
    if(image)
    {
        disc.AddFile(*image);
    }
    else
    {
        disc = NGameCubeWriter::MakeLayout(job, input);
    }
    const NSourcePtr source = disc.Open(input);
    if(job.suffix == QLatin1StringView("gcz"))
    {
        WriteGcz(*source, disc.GetSize(), job.level, out);
    }
    else if(job.suffix == QLatin1StringView("ciso"))
    {
        WriteCiso(*source, disc.GetSize(), out);
    }
    else if(job.suffix == QLatin1StringView("wbfs"))
    {
        WriteUsb(*source, disc.GetSize(), out);
    }
    else
    {
        NWiaPacker::Write(*source, disc.GetSize(), job.suffix == QLatin1StringView("rvz"), job.level, out);
    }
}

}
